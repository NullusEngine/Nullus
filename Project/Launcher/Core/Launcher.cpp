#include "Launcher.h"
#include "Core/LauncherWindowBackend.h"
#include "Gen/LauncherIconIds.generated.h"
#include <cmath>
#include "Core/Filesystem/FileSystem.h"
#include "Engine/UI/UIStyleAssetBinding.h"
#include "LauncherProjectMetadata.h"
#include "Core/LauncherLocalization.h"
#include "Core/LauncherDesignTokens.h"
#include "Core/LauncherProjectRegistry.h"
#include "Core/LauncherSettings.h"
#include "Core/TemplateManager.h"
#include "Core/ProjectCreationService.h"
#include "Core/LauncherNavigation.h"
#include "ProjectCreationWizard.h"
#include <Reflection/JsonConfig.h>
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <fstream>
#include <Rendering/Settings/GraphicsBackendUtils.h>
#include <Rendering/Resources/Loaders/TextureLoader.h>
#include <Rendering/Resources/Texture2D.h>

#include <UI/Controls/Button.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/PanelTreeBuilders.h>
#include <UI/Controls/RemainingControls.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/TableView.h>
#include <UI/Controls/TextField.h>
#include <UI/Binding/UIBinding.h>
#include <UI/Binding/UIDataContext.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Documents/UIDocument.h>
#include <UI/Styling/UIStyleSheet.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <UI/Text/TextLayoutEngine.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UITextMeasure.h>

#include <Engine/Settings/ProjectLaunchOptions.h>
#include <Filesystem/IniFile.h>
#include <Core/ServiceLocator.h>
#include <Debug/Logger.h>
#include <Platform/Utils/SystemCalls.h>
#include <Platform/Process/Process.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/Context/RenderingThreadSystem.h>
#include <Utils/PathParser.h>

#include <Windowing/Dialogs/SelectFolderDialog.h>
#include <Windowing/Inputs/InputManager.h>
#include <Platform/Utils/PlatformFileSystem.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <future>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS
{
using namespace LauncherCore;
using Core::ShaderManager;
namespace
{
    Launcher* g_launcherWindowInstance = nullptr;

NLS::Maths::Vector2 GetElementSurfaceOrigin(const UI::UIElement& element)
{
    NLS::Maths::Vector2 origin {};
    for (auto* current = &element; current != nullptr; current = current->GetParent())
    {
        const auto& rect = current->GetLayoutRect();
        origin.x += rect.x;
        origin.y += rect.y;
    }
    return origin;
}

std::string EnsureTrailingPathSeparator(const std::filesystem::path& path)
{
    auto text = path.lexically_normal().string();
    if (!text.empty() && text.back() != '\\' && text.back() != '/')
        text += Utils::PathParser::Separator();
    return text;
}

std::filesystem::path ResolveLauncherExecutableDirectory()
{
    const auto executablePath = Platform::GetCurrentExecutablePath();
    std::error_code error;
    if (std::filesystem::is_regular_file(executablePath, error))
        return executablePath.parent_path();
    return executablePath;
}

std::filesystem::path ResolveLauncherDataPath(const std::filesystem::path& fileName)
{
    return (ResolveLauncherExecutableDirectory() / fileName).lexically_normal();
}

std::filesystem::path ResolveLauncherAssetsRoot()
{
    return Platform::ResolveInstallResourceRoots().assetsRoot;
}

struct LauncherUiTree
{
    std::unique_ptr<UI::UIElement> root;
    std::vector<std::shared_ptr<const UI::UIStyleSheet>> styleSheets;

    void ApplyStyles() const
    {
        if (root == nullptr)
            return;
        for (const auto& styleSheet : styleSheets)
            if (styleSheet)
                styleSheet->Apply(*root);
    }
};

LauncherUiTree LoadLauncherDocument(const std::filesystem::path& path,
    const std::string_view identityName, const std::string_view instanceKey)
{
    static std::unordered_map<std::string, std::shared_ptr<UI::UIDocument>> documents;
    const auto key = path.lexically_normal().string();
    auto documentIt = documents.find(key);
    if (documentIt == documents.end())
    {
        std::vector<UI::UIDocumentDiagnostic> diagnostics;
        auto loaded = UI::UIDocument::LoadFromFile(path, &diagnostics);
        if (!loaded.has_value() || loaded->GetAsset() == nullptr)
        {
            if (diagnostics.empty())
                NLS_LOG_ERROR("Launcher: failed to load UI document " + path.string());
            for (const auto& diagnostic : diagnostics)
                NLS_LOG_ERROR("Launcher UI document error: " + diagnostic.path + ": " + diagnostic.message);
            return {};
        }
        for (const auto& diagnostic : diagnostics)
        {
            if (diagnostic.error)
                NLS_LOG_ERROR("Launcher UI document error: " + diagnostic.path + ": " + diagnostic.message);
            else
                NLS_LOG_WARNING("Launcher UI document warning: " + diagnostic.path + ": " + diagnostic.message);
        }
        auto cached = std::make_shared<UI::UIDocument>(std::move(*loaded));
        documentIt = documents.emplace(key, std::move(cached)).first;
    }
    const auto& document = documentIt->second;
    if (document == nullptr || document->GetAsset() == nullptr)
        return {};

    LauncherUiTree loaded;
    loaded.styleSheets = document->GetStyleSheets();
    const UI::IdentityScopeGuard documentScope(identityName);
    const UI::IdentityScopeGuard instanceScope(instanceKey);
    if (auto instance = document->Instantiate())
        loaded.root = instance->TakeRoot();
    if (loaded.root == nullptr)
        NLS_LOG_ERROR("Launcher: UI document produced no root element: " + path.string());
    return loaded;
}

LauncherUiTree LoadLauncherTemplateTree(std::string_view name, std::string_view instanceKey)
{
    const auto path = ResolveLauncherAssetsRoot() / "Launcher" / "Templates" /
        (std::string(name) + ".nxml");
    return LoadLauncherDocument(path, name, instanceKey);
}

std::unique_ptr<UI::UIElement> LoadLauncherTemplate(std::string_view name, std::string_view instanceKey)
{
    auto loaded = LoadLauncherTemplateTree(name, instanceKey);
    return std::move(loaded.root);
}

LauncherUiTree LoadLauncherPage(std::string_view name)
{
    const auto path = ResolveLauncherAssetsRoot() / "Launcher" / "Pages" /
        (std::string(name) + ".nxml");
    return LoadLauncherDocument(path, std::string("page-") + std::string(name), name);
}

const char* Tr(LauncherTextKey key)
{
    return GetLauncherLocalization().CStr(key);
}

std::string ReadEnvironmentValue(const char* name)
{
    if (const char* value = std::getenv(name); value != nullptr)
        return value;
    return {};
}

std::string ResolveLauncherLocale()
{
    for (const char* envName : { "NLS_LAUNCHER_LOCALE", "LC_ALL", "LANG" })
    {
        if (const auto normalized = NormalizeLocaleName(ReadEnvironmentValue(envName)); !normalized.empty())
            return normalized;
    }
    try
    {
        if (const auto normalized = NormalizeLocaleName(std::locale("").name()); !normalized.empty())
            return normalized;
    }
    catch (const std::runtime_error&)
    {
    }
    return "en-US";
}

std::string GetRelativeTimeString(const std::string& projectPath)
{
    std::error_code ec;
    const auto writeTime = std::filesystem::last_write_time(projectPath, ec);
    if (ec)
        return std::string(Tr(LauncherTextKey::TimeUnknown));
    using namespace std::chrono;
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto diff = now - writeTime;
    auto totalSeconds = duration_cast<seconds>(diff).count();
    if (totalSeconds < 0) totalSeconds = 0;
    const auto minutes = totalSeconds / 60;
    const auto hours = minutes / 60;
    const auto days = hours / 24;
    const auto years = days / 365;
    if (totalSeconds < 60) return std::to_string(totalSeconds) + " " + Tr(LauncherTextKey::TimeSecondsAgo);
    if (minutes < 60) return std::to_string(minutes) + " " + Tr(LauncherTextKey::TimeMinutesAgo);
    if (hours < 24) return std::to_string(hours) + " " + Tr(LauncherTextKey::TimeHoursAgo);
    if (days < 365) return std::to_string(days) + " " + Tr(LauncherTextKey::TimeDaysAgo);
    return std::to_string(years) + " " + Tr(LauncherTextKey::TimeYearsAgo);
}

std::string ProjectDisplayName(const std::string& projectPath)
{
    return Utils::PathParser::GetElementName(projectPath);
}

const std::vector<Render::EGraphicsBackend>& LauncherBackendChoices()
{
    static const std::vector<Render::EGraphicsBackend> choices{
        Render::EGraphicsBackend::DX12,
        Render::EGraphicsBackend::VULKAN,
        Render::EGraphicsBackend::OPENGL,
        Render::EGraphicsBackend::METAL
    };
    return choices;
}

std::string DescribeProjectBackendDisplay(const std::string& projectPath)
{
    const auto settingsFilePath = ResolveProjectSettingsFilePath(projectPath);
    if (settingsFilePath.empty())
        return std::string(Tr(LauncherTextKey::TimeUnknown));
    Filesystem::IniFile settings(settingsFilePath.string());
    std::string backendName = settings.GetOrDefault<std::string>("graphics_backend", "");
    {
        // The serialized project settings are the single source of truth;
        // the INI key above is only a migration fallback.
        const auto jsonPath = std::filesystem::path(settingsFilePath).parent_path() /
            "ProjectSettings" / "editor-settings.json";
        std::ifstream file(jsonPath);
        if (file.is_open())
        {
            const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            std::string error;
            const Json root = Json::parse(content, error);
            if (error.empty() && root.is_object())
            {
                const Json fields = root["objects"]["editor.project.graphics"]["fields"];
                if (fields.is_object() && fields["graphicsBackend"].is_string() &&
                    !fields["graphicsBackend"].string_value().empty())
                    backendName = fields["graphicsBackend"].string_value();
            }
        }
    }
    if (backendName.empty())
        return std::string(Tr(LauncherTextKey::TimeUnknown));
    if (const auto backend = Render::TryParseGraphicsBackend(backendName); backend.has_value())
        return Render::ToString(backend.value());
    return backendName;
}

std::string DescribeProjectEditorVersionDisplay(const std::string& projectPath)
{
    const auto version = DescribeProjectLastEditorVersion(projectPath);
    return version.empty() ? std::string(Tr(LauncherTextKey::TimeUnknown)) : version;
}

std::string OnOff(const bool value)
{
    return Tr(value ? LauncherTextKey::CommonOn : LauncherTextKey::CommonOff);
}

std::string Truncate(std::string text, const size_t limit)
{
    if (text.size() <= limit)
        return text;
    text.resize(limit > 3u ? limit - 3u : 0u);
    text += "...";
    return text;
}

std::string RhiModeLabel(const Render::RhiThreadModePreference mode)
{
    switch (mode)
    {
    case Render::RhiThreadModePreference::ForceNone: return Tr(LauncherTextKey::RhiNone);
    case Render::RhiThreadModePreference::ForceDedicatedThread: return Tr(LauncherTextKey::RhiDedicatedThread);
    case Render::RhiThreadModePreference::ForceTasks: return Tr(LauncherTextKey::RhiTasks);
    case Render::RhiThreadModePreference::BackendDefault:
    default: return Tr(LauncherTextKey::RhiBackendDefault);
    }
}

Render::RhiThreadModePreference NextRhiMode(const Render::RhiThreadModePreference mode)
{
    switch (mode)
    {
    case Render::RhiThreadModePreference::BackendDefault: return Render::RhiThreadModePreference::ForceNone;
    case Render::RhiThreadModePreference::ForceNone: return Render::RhiThreadModePreference::ForceDedicatedThread;
    case Render::RhiThreadModePreference::ForceDedicatedThread: return Render::RhiThreadModePreference::ForceTasks;
    case Render::RhiThreadModePreference::ForceTasks:
    default: return Render::RhiThreadModePreference::BackendDefault;
    }
}


std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

UI::UILayoutParams FlexContainerLayout(
    const UI::UIStackDirection direction,
    const float width = 0.0f,
    const float height = 0.0f,
    const float grow = 0.0f,
    const float spacing = 0.0f,
    const Maths::Vector2 padding = {},
    const UI::UIAlign align = UI::UIAlign::Stretch,
    const UI::UIJustify justify = UI::UIJustify::Start,
    const bool clip = true)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Flex;
    layout.direction = direction;
    layout.size = { width, height };
    layout.flexGrow = grow;
    layout.flexShrink = grow > 0.0f ? 1.0f : 0.0f;
    layout.spacing = spacing;
    layout.padding = padding;
    layout.align = align;
    layout.justify = justify;
    layout.clipChildren = clip;
    return layout;
}

UI::UILayoutParams FlexItemLayout(const float width = 0.0f, const float height = 0.0f,
    const float grow = 0.0f, const float minWidth = 0.0f)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { width, height };
    layout.minSize.x = minWidth;
    layout.flexGrow = grow;
    layout.flexShrink = grow > 0.0f ? 1.0f : 0.0f;
    return layout;
}

std::unique_ptr<UI::UIElement> MakeFlexPanel(std::string name, UI::UIStackDirection direction,
    float width = 0.0f, float height = 0.0f, float grow = 0.0f, float spacing = 0.0f,
    Maths::Vector2 padding = {}, Maths::Color background = { 0.0f, 0.0f, 0.0f, 0.0f },
    UI::UIJustify justify = UI::UIJustify::Start)
{
    auto panel = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, std::move(name));
    panel->SetLayout(FlexContainerLayout(direction, width, height, grow, spacing, padding,
        UI::UIAlign::Stretch, justify, true));
    panel->SetBackgroundColor(background);
    panel->SetInteractive(false);
    return panel;
}

std::unique_ptr<UI::Label> MakeHubLabel(std::string name, std::string text,
    uint16_t fontSize = 16u, Maths::Color color = LauncherDesign::kColorText,
    float width = 0.0f, float height = 24.0f, float grow = 0.0f)
{
    auto label = std::make_unique<UI::Label>(std::move(name));
    label->SetText(std::move(text));
    label->SetFont(label->GetFontAssetId(), fontSize);
    label->SetColor(color);
    label->SetLayout(FlexItemLayout(width, height, grow));
    return label;
}

std::unique_ptr<UI::Button> MakeHubButton(std::string name, std::string text,
    std::function<void()> action, float width = 0.0f, float height = LauncherDesign::kControlHeight,
    Maths::Color background = LauncherDesign::kColorControl, bool selected = false)
{
    auto button = std::make_unique<UI::Button>(std::move(name));
    button->SetText(std::move(text));
    button->SetSelected(selected);
    button->SetEnabled(static_cast<bool>(action));
    button->SetBackgroundColor(background);
    button->SetCornerRadius(4.0f);
    button->SetLayout(FlexItemLayout(width, height));
    if (action)
    {
        button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent& event)
        {
            action();
            event.StopPropagation();
        });
    }
    return button;
}

std::unique_ptr<UI::TextField> MakeHubField(std::string name, std::string text,
    std::string placeholder, std::function<void(std::string_view)> changed,
    float width = 0.0f, float grow = 1.0f)
{
    auto field = std::make_unique<UI::TextField>(std::move(name));
    UI::TextFieldOptions options;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.placeholder = std::move(placeholder);
    field->Synchronize(std::move(text), options);
    field->SetBackgroundColor(LauncherDesign::kColorControl);
    field->SetHoverBorderColor(LauncherDesign::kColorBorder);
    field->SetFocusBorderColor(LauncherDesign::kColorAccent);
    field->SetCornerRadius(4.0f);
    field->SetFont(field->GetFontAssetId(), 16u);
    field->SetLayout(FlexItemLayout(width, LauncherDesign::kControlHeight, grow));
    field->AddEventListener(UI::UIEventType::ValueChanged, [changed = std::move(changed)](UI::UIEvent& event)
    {
        if (changed)
            changed(static_cast<const UI::TextField&>(*event.target).GetEditBuffer());
    });
    field->AddEventListener(UI::UIEventType::PointerDown, [](UI::UIEvent& event)
    {
        if (auto* target = dynamic_cast<UI::TextField*>(event.target))
            (void)target->BeginEdit(false);
    });
    return field;
}

std::unique_ptr<UI::Image> MakeHubImage(std::string name, UI::UiTextureId texture,
    uint32_t textureWidth, uint32_t textureHeight, float width, float height,
    Maths::Color tint = LauncherDesign::kColorText)
{
    auto image = std::make_unique<UI::Image>(std::move(name));
    UI::ImageOptions options;
    options.textureId = texture.value;
    options.textureGeneration = texture.generation;
    options.textureWidth = textureWidth;
    options.textureHeight = textureHeight;
    options.fit = UI::EImageFit::Contain;
    options.tint = tint;
    options.uvTopLeft = { 0.0f, 1.0f };
    options.uvBottomRight = { 1.0f, 0.0f };
    options.hasTextureUv = true;
    (void)image->Synchronize(options);
    image->SetLayout(FlexItemLayout(width, height));
    image->SetInteractive(false);
    return image;
}

void BindHubImage(UI::UIElement& root, const std::string_view name, const UI::UiTextureId texture,
    const uint32_t textureWidth, const uint32_t textureHeight, const Maths::Color tint = LauncherDesign::kColorText)
{
    auto* image = dynamic_cast<UI::Image*>(root.FindByName(std::string(name)));
    if (image == nullptr || !texture.IsValid())
        return;

    auto options = image->GetOptions();
    options.textureId = texture.value;
    options.textureGeneration = texture.generation;
    options.textureWidth = textureWidth;
    options.textureHeight = textureHeight;
    options.fit = UI::EImageFit::Contain;
    options.tint = tint;
    options.uvTopLeft = { 0.0f, 1.0f };
    options.uvBottomRight = { 1.0f, 0.0f };
    options.hasTextureUv = true;
    (void)image->Synchronize(options);
    image->SetInteractive(false);
}

void BindHubText(UI::UIElement& root, const std::string_view name, std::string text)
{
    if (auto* element = root.FindByName(std::string(name)))
        element->SetText(std::move(text));
}

void BindNxmlText(UI::UIElement& root, UI::UIDataContext& context, UI::UIBindingEngine& bindings,
    const std::string_view name, std::string text)
{
    auto* element = root.FindByName(std::string(name));
    if (element == nullptr)
        return;

    const auto& path = element->GetBindingPath();
    if (path.empty())
    {
        element->SetText(std::move(text));
        return;
    }

    context.Set(path, UI::UIValue{ std::move(text) }, false);
    (void)bindings.Bind(context, *element, path, UI::UIBindingProperty::Text, UI::UIBindingMode::OneTime);
}

void BindHubClick(UI::UIElement& root, const std::string_view name, std::function<void()> action)
{
    auto* button = dynamic_cast<UI::Button*>(root.FindByName(std::string(name)));
    if (button == nullptr)
        return;
    button->SetEnabled(static_cast<bool>(action));
    if (action)
        button->AddEventListener(UI::UIEventType::Click,
            [action = std::move(action)](UI::UIEvent& event)
            {
                action();
                event.StopPropagation();
            });
}

void BindHubTextField(UI::UIElement& root, const std::string_view name, std::string value,
    std::string placeholder, std::function<void(std::string_view)> changed)
{
    auto* field = dynamic_cast<UI::TextField*>(root.FindByName(std::string(name)));
    if (field == nullptr)
        return;
    UI::TextFieldOptions options;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.placeholder = std::move(placeholder);
    field->Synchronize(std::move(value), options);
    field->SetTooltip(options.placeholder);
    field->AddEventListener(UI::UIEventType::ValueChanged,
        [changed = std::move(changed)](UI::UIEvent& event)
        {
            if (changed)
                changed(static_cast<const UI::TextField&>(*event.target).GetEditBuffer());
        });
    field->AddEventListener(UI::UIEventType::PointerDown, [](UI::UIEvent& event)
    {
        if (auto* target = dynamic_cast<UI::TextField*>(event.target))
            (void)target->BeginEdit(false);
    });
}

void SetUiClass(UI::UIElement* element, const std::string_view className, const bool enabled)
{
    if (element == nullptr)
        return;
    if (enabled)
        element->AddClass(std::string(className));
    else
        element->RemoveClass(className);
}

std::unique_ptr<UI::Button> MakeHubIconTextButton(std::string name, std::string label,
    std::function<void()> action, UI::UiTextureId icon, float width, float height,
    Maths::Color background, const std::string_view tooltip)
{
    constexpr uint16_t labelFontSize = 16u;
    const float measuredTextWidth = UI::MeasureTextWidth(label, labelFontSize);
    const auto codepointCount = std::count_if(label.begin(), label.end(), [](const unsigned char byte)
    {
        return (byte & 0xc0u) != 0x80u;
    });
    const float labelWidth = measuredTextWidth > 0.0f
        ? measuredTextWidth
        : static_cast<float>(codepointCount) * static_cast<float>(labelFontSize) * 0.6f;

    auto button = MakeHubButton(std::move(name), {}, std::move(action), width, height, background);
    button->SetTooltip(std::string(tooltip));
    button->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal, width, height,
        0.0f, 8.0f, { 12.0f, 0.0f }, UI::UIAlign::Center, UI::UIJustify::Center));
    if (icon.IsValid())
        button->AddChild(MakeHubImage("button-icon", icon, 24u, 24u, 20.0f, 20.0f));
    auto text = MakeHubLabel("button-label", std::move(label), labelFontSize,
        LauncherDesign::kColorText, labelWidth, 24.0f);
    auto textStyle = text->GetStyle();
    textStyle.textAlign = UI::UITextAlign::Center;
    text->SetStyle(textStyle);
    button->AddChild(std::move(text));
    return button;
}

std::unique_ptr<UI::Button> MakeHubIconButton(std::string name, UI::UiTextureId icon,
    std::function<void()> action, float size, Maths::Color background,
    const std::string_view tooltip, Maths::Color tint = LauncherDesign::kColorText)
{
    auto button = MakeHubButton(std::move(name), {}, std::move(action), size, size, background);
    button->SetTooltip(std::string(tooltip));
    button->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal, size, size,
        0.0f, 0.0f, {}, UI::UIAlign::Center, UI::UIJustify::Center));
    button->SetCornerRadius(4.0f);
    if (icon.IsValid())
        button->AddChild(MakeHubImage("button-icon", icon, 24u, 24u,
            size * 0.56f, size * 0.56f, tint));
    return button;
}
}

class LauncherPanel final : public UI::Panel
{
public:
    LauncherPanel(bool& ready, std::string& path, std::string& projectName, std::string& editorExecutablePath,
        TemplateManager& templates, const std::filesystem::path& templateRoot,
        Windowing::Window* window, UI::UiTextureId brandTexture,
        uint32_t brandTextureWidth, uint32_t brandTextureHeight, UI::UiTextureId projectsIcon,
        UI::UiTextureId installsIcon, UI::UiTextureId settingsIcon, UI::UiTextureId searchIcon,
        LauncherActionIconIds actionIcons)
        : UI::Panel({.name = "Nullus Launcher", .identity = "launcher", .dock = UI::EPanelDock::Center, .opened = true}),
          m_ready(ready), m_path(path), m_projectName(projectName), m_editorExecutablePath(editorExecutablePath),
          m_templates(templates), m_templateRoot(templateRoot), m_window(window), m_brandTexture(brandTexture),
          m_brandTextureWidth(brandTextureWidth), m_brandTextureHeight(brandTextureHeight),
          m_projectsIcon(projectsIcon), m_installsIcon(installsIcon), m_settingsIcon(settingsIcon),
          m_searchIcon(searchIcon), m_actionIcons(actionIcons)
    {
        m_settings.Load();
        m_projectRegistry.Load();
        m_projects = m_projectRegistry.GetPaths();
        if (!m_projects.empty()) m_selectedProject = m_projects.front();

        const auto& preferences = m_settings.GetHubPreferences();
        m_sort = preferences.projectSort == "name" ? SortColumn::Name :
            preferences.projectSort == "editor" ? SortColumn::EditorVersion : SortColumn::Modified;
        m_sortAscending = preferences.projectSortAscending;
        m_lastWindowWidth = preferences.windowWidth;
        m_lastWindowHeight = preferences.windowHeight;
        m_lastWindowMaximized = preferences.windowMaximized;
        const auto installs = m_settings.GetEngineInstallationViews();
        const auto preferred = m_settings.GetDefaultEngineExecutablePath();
        const auto selected = std::find_if(installs.begin(), installs.end(), [&](const LauncherInstallView& install)
        {
            return install.isValid && Platform::ArePathsEquivalent(install.executablePath, preferred);
        });
        if (selected != installs.end())
            m_newEditorPath = selected->executablePath;
        else if (const auto firstValid = std::find_if(installs.begin(), installs.end(),
            [](const LauncherInstallView& install) { return install.isValid; }); firstValid != installs.end())
            m_newEditorPath = firstValid->executablePath;

        RefreshInstallViews();
    }

    void RegisterProject(const std::string& path)
    {
        if (path.empty()) return;
        m_projectRegistry.Add(path);
        m_projects = m_projectRegistry.GetPaths();
        m_projectRegistry.Save();
        m_settings.RecordOpenedProject(path);
        m_settings.Save();
        if (m_selectedProject.empty()) m_selectedProject = path;
    }

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    bool ProcessPendingOperations();

private:
    class ProjectTableModel final : public UI::TableModel
    {
    public:
        void SetPaths(std::vector<std::string> paths) { m_paths = std::move(paths); }
        [[nodiscard]] uint32_t GetRowCount() const override
        {
            return static_cast<uint32_t>((std::min)(m_paths.size(),
                static_cast<size_t>((std::numeric_limits<uint32_t>::max)())));
        }
        void GetRow(const uint32_t index, UI::TableRow& out) const override
        {
            out = {};
            if (index >= m_paths.size())
                return;
            out.rowId = static_cast<uint64_t>(index) + 1u;
            out.selectable = false;
            out.cells.push_back({ m_paths[index], std::nullopt, 0u });
        }
        [[nodiscard]] std::string_view GetPath(const uint32_t index) const
        {
            return index < m_paths.size() ? std::string_view(m_paths[index]) : std::string_view{};
        }

    private:
        std::vector<std::string> m_paths;
    };

    void FlushProjectsFile() const
    {
        m_projectRegistry.Save();
    }

    void LaunchSelectedProject()
    {
        LaunchProject();
        if (!m_error.empty())
            return;
        m_ready = true;
        if (m_window != nullptr)
            m_window->SetShouldClose(true);
    }

    void SelectProject(const std::string& path)
    {
        m_selectedProject = path;
        m_openProjectMenu.clear();
        m_launchOptionsLoaded = false;
        m_launchOptionsError.clear();
    }

    void RefreshInstallViews()
    {
        m_installViews = m_settings.GetEngineInstallationViews();
    }

    void LaunchProject()
    {
        if (m_selectedProject.empty())
        {
            m_error = Tr(LauncherTextKey::ProjectLaunchFailed);
            return;
        }

        const auto inspection = ProjectRegistry::Inspect(m_selectedProject);
        if (inspection.state != ProjectRecordState::Valid)
        {
            m_error = Tr(ProjectStateKey(m_selectedProject));
            return;
        }

        const auto bound = ReadProjectLastEditorExecutable(m_selectedProject);
        if (m_settings.IsRegisteredEngineExecutablePath(bound))
        {
            m_editorExecutablePath = bound;
        }
        else if (m_settings.HasValidDefaultEngineExecutablePath())
        {
            m_editorExecutablePath = m_settings.GetDefaultEngineExecutablePath();
        }
        else
        {
            const auto installs = GetValidInstalls();
            if (installs.empty())
            {
                m_error = Tr(LauncherTextKey::ProjectEditorMissing);
                return;
            }
            m_editorExecutablePath = installs.front().executablePath;
        }

        m_path = m_selectedProject;
        m_projectName = ProjectDisplayName(m_selectedProject);
        m_settings.RecordOpenedProject(m_selectedProject);
        m_settings.Save();
        m_ready = true;
        Close();
    }

    void RemoveSelected()
    {
        if (m_selectedProject.empty()) return;
        m_projectRegistry.RemoveRecord(m_selectedProject);
        m_projects = m_projectRegistry.GetPaths();
        m_settings.ForgetProjectPath(m_selectedProject);
        m_selectedProject = m_projects.empty() ? std::string{} : m_projects.front();
        FlushProjectsFile();
        m_settings.Save();
    }

    void AddExistingProject()
    {
        auto dialog = std::make_unique<Dialogs::OpenFileDialog>("Open Nullus project", "",
            std::vector<std::string>{ "Nullus project", "*.nullus" });
        m_open = std::move(dialog);
    }

    void CreateProject();

    void BuildFlexShell(UI::UIElement& root, float width, float height);
    void BuildFlexNavigation(UI::UIElement& parent);
    void BuildFlexProjectsPage(UI::UIElement& parent, float width, float height);
    void BuildFlexInstallsPage(UI::UIElement& parent, float width, float height);
    void BuildFlexTemplatesPage(UI::UIElement& parent, float width, float height);
    void BuildFlexNewProjectPage(UI::UIElement& parent, float width, float height);
    void BuildFlexSettingsPage(UI::UIElement& parent, float width, float height);
    void BuildProjectsPageDocument(UI::UIElement& parent, float width, float height);
    [[nodiscard]] std::unique_ptr<UI::UIElement> BuildProjectItem(const std::string& project,
        size_t index, bool grid);
    void BuildInstallsPageDocument(UI::UIElement& parent, float width, float height);
    void BuildTemplatesPageDocument(UI::UIElement& parent, float width, float height);
    void BuildNewProjectPageDocument(UI::UIElement& parent, float width, float height);
    void BuildSettingsPageDocument(UI::UIElement& parent, float width, float height);
    void EnsureTemplatesLoaded();
    [[nodiscard]] ProjectCreationConfig BuildProjectCreationConfig() const;
    [[nodiscard]] const ProjectTemplate* GetSelectedTemplate() const;
    [[nodiscard]] std::vector<LauncherInstallView> GetValidInstalls() const;
    [[nodiscard]] std::string ProjectStateText(const std::filesystem::path& path) const;
    [[nodiscard]] std::string ProjectEditorText(const std::filesystem::path& path) const;
    void OpenProject(const std::string& path);
    void ToggleProjectFavorite(const std::string& path);
    void RemoveProjectRecord(const std::string& path);
    void RelocateProject(const std::string& oldPath, const std::string& selectedFile);
    void AssignProjectEditor(const std::string& projectPath, const std::string& executablePath);
    void OpenFolder(const std::filesystem::path& path);
    void SaveWindowPreferences(float width, float height);
    [[nodiscard]] LauncherTextKey ProjectStateKey(const std::filesystem::path& path) const;

    enum class SortColumn { Name, Modified, Backend, EditorVersion };
    void ToggleSort(SortColumn column);
    [[nodiscard]] std::vector<std::string> SortedProjects() const;

    bool& m_ready;
    std::string& m_path;
    std::string& m_projectName;
    std::string& m_editorExecutablePath;
    TemplateManager& m_templates;
    std::filesystem::path m_templateRoot;
    bool m_templatesLoaded = false;
    Windowing::Window* m_window = nullptr;
    UI::UiTextureId m_brandTexture{};
    uint32_t m_brandTextureWidth = 0u;
    uint32_t m_brandTextureHeight = 0u;
    UI::UiTextureId m_projectsIcon{};
    UI::UiTextureId m_installsIcon{};
    UI::UiTextureId m_settingsIcon{};
    UI::UiTextureId m_searchIcon{};
    LauncherActionIconIds m_actionIcons{};
    LauncherSettings m_settings{ ResolveLauncherDataPath("launcher.ini") };
    ProjectRegistry m_projectRegistry{ ResolveLauncherDataPath("projects.ini") };
    std::vector<std::string> m_projects;
    ProjectTableModel m_projectTableModel;
    float m_projectTableScrollOffset = 0.0f;
    std::string m_selectedProject;
    std::string m_search;
    std::string m_error;
    std::string m_status;
    enum class View { Projects, Installs, Templates, NewProject, Settings };
    View m_view = View::Projects;
    enum class ProjectFilter { Recent, All, Starred };
    ProjectFilter m_projectFilter = ProjectFilter::Recent;
    SortColumn m_sort = SortColumn::Modified;
    bool m_sortAscending = false;
    bool m_showProjectGrid = false;
    bool m_showLaunchOptions = false;
    std::string m_openProjectMenu;
    Maths::Vector2 m_projectMenuAnchor{};
    std::string m_openInstallMenu;
    std::string m_relocateProjectPath;
    std::string m_relocateInstallPath;
    std::vector<LauncherInstallView> m_installViews;
    std::string m_installPath;
    bool m_launchOptionsLoaded = false;
    std::string m_launchOptionsError;
    Engine::ProjectLaunchOptions m_launchOptions{};
    std::unique_ptr<Dialogs::OpenFileDialog> m_open;
    std::unique_ptr<Dialogs::OpenFileDialog> m_engineDialog;
    std::unique_ptr<Dialogs::OpenFileDialog> m_relocateProjectDialog;
    std::unique_ptr<Dialogs::OpenFileDialog> m_relocateInstallDialog;
    std::unique_ptr<Dialogs::SelectFolderDialog> m_locationDialog;
    std::string m_newName = "NewProject";
    std::string m_newLocation = ResolveLauncherExecutableDirectory().string();
    std::string m_newLocationDraft;
    bool m_newLocationDraftActive = false;
    std::string m_newEditorPath;
    int m_newTemplateIndex = 0;
    std::string m_newCategory;
    std::string m_templateSearch;
    std::string m_lastClickedProject;
    std::chrono::steady_clock::time_point m_lastProjectClick{};
    int m_newVersionIndex = -1;
    int m_newBackendIndex = 0;
    std::string m_newWidthText = "1280";
    std::string m_newHeightText = "720";
    int m_newSampleCount = 4;
    bool m_newVsync = true;
    bool m_newMultisampling = true;
    bool m_newAdvanced = false;
    std::future<LauncherCore::ProjectCreationResult> m_projectCreation;
    bool m_creationInProgress = false;
    bool m_windowPreferencesDirty = false;
    int m_lastWindowWidth = 0;
    int m_lastWindowHeight = 0;
    bool m_lastWindowMaximized = false;
    std::chrono::steady_clock::time_point m_lastWindowResize{};
};

void LauncherPanel::ToggleSort(const SortColumn column)
{
    if (m_sort == column)
    {
        m_sortAscending = !m_sortAscending;
    }
    else
    {
        m_sort = column;
        m_sortAscending = column == SortColumn::Name;
    }
    const char* sort = m_sort == SortColumn::Name ? "name" :
        m_sort == SortColumn::EditorVersion ? "editor" : "modified";
    m_settings.SetProjectSort(sort, m_sortAscending);
    m_settings.Save();
}

std::unique_ptr<UI::UIElement> LauncherPanel::BuildProjectItem(const std::string& project,
    const size_t index, const bool grid)
{
    const bool valid = ProjectRegistry::Inspect(project).state == ProjectRecordState::Valid;
    const bool selected = project == m_selectedProject;
    const bool favorite = m_settings.IsProjectFavorite(project);
    const char* templateName = grid ? "ProjectCard" : "ProjectRow";
    auto itemDocument = LoadLauncherTemplateTree(templateName,
        std::string(templateName) + "-" + std::to_string(index));
    auto* item = itemDocument.root.get();
    if (item == nullptr)
        return {};

    if (selected)
        item->AddClass("selected");
    if (!valid)
        item->AddClass("invalid");
    item->SetTooltip(project);

    const auto displayName = ProjectDisplayName(project);
    const auto modified = GetRelativeTimeString(project);
    const auto editorVersion = ProjectEditorText(project);
    UI::UIDataContext rowContext;
    UI::UIBindingEngine rowBindings;

    const auto selectProject = [this, project]
    {
        const auto now = std::chrono::steady_clock::now();
        const bool doubleClick = m_lastClickedProject == project &&
            now - m_lastProjectClick < std::chrono::milliseconds(500);
        m_lastClickedProject = project;
        m_lastProjectClick = now;
        m_openProjectMenu.clear();
        SelectProject(project);
        if (doubleClick)
            OpenProject(project);
    };
    item->AddEventListener(UI::UIEventType::Click, [selectProject](UI::UIEvent& event)
    {
        selectProject();
        event.StopPropagation();
    });
    item->AddEventListener(UI::UIEventType::ContextMenu, [this, project](UI::UIEvent& event)
    {
        SelectProject(project);
        m_openProjectMenu = project;
        m_projectMenuAnchor = event.position;
        auto* page = event.target;
        while (page != nullptr && page->GetName() != "projects-page")
            page = page->GetParent();
        if (page != nullptr)
        {
            const auto pageOrigin = GetElementSurfaceOrigin(*page);
            m_projectMenuAnchor = { event.position.x - pageOrigin.x, event.position.y - pageOrigin.y };
        }
        event.StopPropagation();
    });

    BindNxmlText(*item, rowContext, rowBindings, grid ? "project-card-name" : "project-row-name", displayName);
    BindNxmlText(*item, rowContext, rowBindings, grid ? "project-card-path" : "project-row-path",
        grid ? project + "  •  " + ProjectStateText(project) : project);
    BindHubImage(*item, grid ? "project-card-icon" : "project-row-icon", m_projectsIcon,
        64u, 64u, selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);

    const auto lastEditor = ReadProjectLastEditorExecutable(project);
    if (grid)
    {
        BindNxmlText(*item, rowContext, rowBindings, "project-card-metadata", modified + "  ·  " + editorVersion);
        if (auto* metadataLabel = item->FindByName("project-card-metadata"))
            metadataLabel->SetTooltip(lastEditor.empty() ? project : lastEditor);
        BindHubImage(*item, "project-card-star-icon",
            favorite ? m_actionIcons.starFilled : m_actionIcons.starOutline, 24u, 24u,
            favorite ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
        BindHubImage(*item, "project-card-more-icon", m_actionIcons.more, 24u, 24u);
        BindHubClick(*item, "project-card-star", [this, project] { ToggleProjectFavorite(project); });
        if (auto* more = item->FindByName("project-card-more"))
            more->AddEventListener(UI::UIEventType::Click, [this, project](UI::UIEvent& event)
            {
                m_openProjectMenu = m_openProjectMenu == project ? std::string{} : project;
                auto* page = event.target;
                while (page != nullptr && page->GetName() != "projects-page")
                    page = page->GetParent();
                if (page != nullptr)
                {
                    const auto pageOrigin = GetElementSurfaceOrigin(*page);
                    m_projectMenuAnchor = { event.position.x - pageOrigin.x, event.position.y - pageOrigin.y };
                }
                event.StopPropagation();
            });
        if (auto* cardPath = item->FindByName("project-card-path"))
            cardPath->SetTooltip(project);
    }
    else
    {
        BindNxmlText(*item, rowContext, rowBindings, "project-row-status",
            valid ? std::string{} : ProjectStateText(project));
        BindNxmlText(*item, rowContext, rowBindings, "project-row-editor", editorVersion);
        BindNxmlText(*item, rowContext, rowBindings, "project-row-modified", modified);
        if (auto* editor = item->FindByName("project-row-editor"))
            editor->SetTooltip(lastEditor);
        if (auto* modifiedLabel = item->FindByName("project-row-modified"))
            modifiedLabel->SetTooltip(project);
        if (auto* status = item->FindByName("project-row-status"))
            status->SetTooltip(ProjectStateText(project));
        BindHubImage(*item, "project-row-star-icon",
            favorite ? m_actionIcons.starFilled : m_actionIcons.starOutline, 24u, 24u,
            favorite ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
        BindHubImage(*item, "project-row-more-icon", m_actionIcons.more, 24u, 24u);
        BindHubClick(*item, "project-row-star", [this, project] { ToggleProjectFavorite(project); });
        if (auto* more = item->FindByName("project-row-more"))
            more->AddEventListener(UI::UIEventType::Click, [this, project](UI::UIEvent& event)
            {
                m_openProjectMenu = m_openProjectMenu == project ? std::string{} : project;
                auto* page = event.target;
                while (page != nullptr && page->GetName() != "projects-page")
                    page = page->GetParent();
                if (page != nullptr)
                {
                    const auto pageOrigin = GetElementSurfaceOrigin(*page);
                    m_projectMenuAnchor = { event.position.x - pageOrigin.x, event.position.y - pageOrigin.y };
                }
                event.StopPropagation();
            });
    }

    return std::move(itemDocument.root);
}

std::vector<std::string> LauncherPanel::SortedProjects() const
{
    const auto needle = LowerAscii(m_search);
    std::vector<std::string> projects;
    std::vector<std::string> source;
    if (m_projectFilter == ProjectFilter::Recent)
    {
        source = m_settings.GetHubPreferences().recentProjects;
        if (source.empty())
            source = m_projects;
    }
    else if (m_projectFilter == ProjectFilter::Starred)
    {
        source = m_settings.GetHubPreferences().favoriteProjects;
    }
    else
    {
        source = m_projects;
    }
    for (const auto& project : source)
    {
        if (std::find(m_projects.begin(), m_projects.end(), project) == m_projects.end())
            continue;
        if (needle.empty() ||
            LowerAscii(ProjectDisplayName(project)).find(needle) != std::string::npos ||
            LowerAscii(project).find(needle) != std::string::npos)
            projects.push_back(project);
    }

    const auto modifiedTime = [](const std::string& path)
    {
        std::error_code error;
        const auto time = std::filesystem::last_write_time(path, error);
        return error ? std::filesystem::file_time_type::min() : time;
    };
    std::stable_sort(projects.begin(), projects.end(), [&](const std::string& left, const std::string& right)
    {
        const int order = [&]()
        {
            switch (m_sort)
            {
            case SortColumn::Name:
            {
                const auto leftName = LowerAscii(ProjectDisplayName(left));
                const auto rightName = LowerAscii(ProjectDisplayName(right));
                return leftName < rightName ? -1 : leftName > rightName ? 1 : 0;
            }
            case SortColumn::Backend:
                return LowerAscii(DescribeProjectBackendDisplay(left)) < LowerAscii(DescribeProjectBackendDisplay(right)) ? -1 :
                    LowerAscii(DescribeProjectBackendDisplay(left)) > LowerAscii(DescribeProjectBackendDisplay(right)) ? 1 : 0;
            case SortColumn::EditorVersion:
            {
                const auto leftVersion = LowerAscii(ProjectEditorText(left));
                const auto rightVersion = LowerAscii(ProjectEditorText(right));
                return leftVersion < rightVersion ? -1 : leftVersion > rightVersion ? 1 : 0;
            }
            case SortColumn::Modified:
            default:
            {
                const auto leftTime = modifiedTime(left);
                const auto rightTime = modifiedTime(right);
                return leftTime < rightTime ? -1 : leftTime > rightTime ? 1 : 0;
            }
            }
        }();
        if (order == 0)
            return left < right;
        return m_sortAscending ? order < 0 : order > 0;
    });
    return projects;
}

std::vector<LauncherInstallView> LauncherPanel::GetValidInstalls() const
{
    auto installs = m_settings.GetEngineInstallationViews();
    std::erase_if(installs, [](const LauncherInstallView& install) { return !install.isValid; });
    return installs;
}

LauncherTextKey LauncherPanel::ProjectStateKey(const std::filesystem::path& path) const
{
    switch (ProjectRegistry::Inspect(path).state)
    {
    case ProjectRecordState::MissingDirectory: return LauncherTextKey::ProjectMissingDirectory;
    case ProjectRecordState::MissingConfiguration: return LauncherTextKey::ProjectMissingConfiguration;
    case ProjectRecordState::InvalidConfiguration: return LauncherTextKey::ProjectInvalidConfiguration;
    case ProjectRecordState::Valid: return LauncherTextKey::ProjectValid;
    }
    return LauncherTextKey::ProjectInvalidConfiguration;
}

std::string LauncherPanel::ProjectStateText(const std::filesystem::path& path) const
{
    return Tr(ProjectStateKey(path));
}

std::string LauncherPanel::ProjectEditorText(const std::filesystem::path& path) const
{
    const auto executable = ReadProjectLastEditorExecutable(path);
    if (executable.empty())
        return Tr(LauncherTextKey::VersionUnavailable);
    const auto found = std::find_if(m_installViews.begin(), m_installViews.end(), [&](const LauncherInstallView& install)
    {
        return Platform::ArePathsEquivalent(install.executablePath, executable);
    });
    if (found == m_installViews.end() || !found->isValid || found->versionLabel.empty())
        return Tr(LauncherTextKey::VersionUnavailable);
    return found->versionLabel;
}

void LauncherPanel::OpenProject(const std::string& path)
{
    SelectProject(path);
    m_error.clear();
    LaunchProject();
    if (m_ready && m_window != nullptr)
        m_window->SetShouldClose(true);
}

void LauncherPanel::ToggleProjectFavorite(const std::string& path)
{
    m_settings.SetProjectFavorite(path, !m_settings.IsProjectFavorite(path));
    m_settings.Save();
}

void LauncherPanel::RemoveProjectRecord(const std::string& path)
{
    if (!m_projectRegistry.RemoveRecord(path))
        return;
    m_settings.ForgetProjectPath(path);
    m_settings.Save();
    m_projectRegistry.Save();
    m_projects = m_projectRegistry.GetPaths();
    if (m_selectedProject == path)
        m_selectedProject = m_projects.empty() ? std::string{} : m_projects.front();
    m_openProjectMenu.clear();
    m_status = Tr(LauncherTextKey::RemoveProjectFromHub);
}

void LauncherPanel::RelocateProject(const std::string& oldPath, const std::string& selectedFile)
{
    const auto newPath = std::filesystem::path(selectedFile).parent_path();
    if (ProjectRegistry::Inspect(newPath).state != ProjectRecordState::Valid)
    {
        m_error = Tr(ProjectStateKey(newPath));
        return;
    }
    if (!m_projectRegistry.RelocateRecord(oldPath, newPath))
    {
        m_error = Tr(LauncherTextKey::ProjectLaunchFailed);
        return;
    }
    m_projectRegistry.Save();
    m_projects = m_projectRegistry.GetPaths();
    const bool wasFavorite = m_settings.IsProjectFavorite(oldPath);
    m_settings.ForgetProjectPath(oldPath);
    if (wasFavorite)
        m_settings.SetProjectFavorite(newPath, true);
    m_settings.RecordOpenedProject(newPath);
    m_settings.Save();
    if (m_selectedProject == oldPath)
        m_selectedProject = newPath.string();
    m_status = Tr(LauncherTextKey::ProjectValid);
    m_error.clear();
}

void LauncherPanel::AssignProjectEditor(const std::string& projectPath, const std::string& executablePath)
{
    if (!m_settings.IsRegisteredEngineExecutablePath(executablePath))
    {
        m_error = Tr(LauncherTextKey::InvalidEngineExecutable);
        return;
    }
    if (!WriteProjectLastEditorExecutable(projectPath, executablePath))
    {
        m_error = Tr(LauncherTextKey::SaveFailed);
        return;
    }
    m_status = Tr(LauncherTextKey::ProjectEditorUpdated);
    m_error.clear();
}

void LauncherPanel::OpenFolder(const std::filesystem::path& path)
{
    if (path.empty())
        return;
    NLS::Platform::SystemCalls::ShowInExplorer(path.string());
}

std::unique_ptr<UI::UIElement> LauncherPanel::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());

    std::unique_ptr<UI::UIElement> root;
    UI::UIElement* contentRoot = nullptr;
    const auto launcherDocumentPath = ResolveLauncherAssetsRoot() / "Launcher" / "Launcher.nxml";
    auto loaded = LoadLauncherDocument(launcherDocumentPath, "launcher-shell", "shell");
    root = std::move(loaded.root);
    if (root != nullptr)
        contentRoot = root->FindByName("dynamic-content");
    if (root == nullptr)
        root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "launcher-root");
    if (contentRoot == nullptr)
        contentRoot = root.get();

    root->SetLayout(FlexContainerLayout(UI::UIStackDirection::Vertical, width, height));
    if (contentRoot != root.get())
        contentRoot->SetLayout(FlexContainerLayout(UI::UIStackDirection::Vertical, 0.0f, 0.0f, 1.0f));
    BuildFlexShell(*contentRoot, width, height);
    for (const auto& styleSheet : loaded.styleSheets)
        if (styleSheet)
            styleSheet->Apply(*root);
    if (auto* advancedFields = root->FindByName("new-project-advanced-fields"))
    {
        // The shell applies its shared style sheets after the page builder returns.
        // Reassert the model state after that final pass so the collapsed base rule
        // cannot hide the advanced controls again.
        auto layout = advancedFields->GetLayout();
        layout.display = m_newAdvanced ? UI::UIDisplay::Flex : UI::UIDisplay::None;
        advancedFields->SetLayout(layout);
    }
    SaveWindowPreferences(width, height);
    return root;
}


bool LauncherPanel::ProcessPendingOperations()
{
    bool changed = false;
    if (m_open && m_open->Ready(0))
    {
        changed = true;
        const auto paths = m_open->Result();
        m_open.reset();
        if (!paths.empty())
        {
            const auto projectPath = std::filesystem::path(paths.front()).parent_path().string();
            RegisterProject(projectPath);
            SelectProject(projectPath);
            m_error.clear();
            m_status.clear();
        }
    }

    if (m_locationDialog && m_locationDialog->Ready(0))
    {
        changed = true;
        const auto location = m_locationDialog->Result();
        m_locationDialog.reset();
        if (!location.empty())
        {
            m_newLocation = location;
            m_newLocationDraft.clear();
            m_newLocationDraftActive = false;
        }
    }

    if (m_engineDialog && m_engineDialog->Ready(0))
    {
        changed = true;
        const auto paths = m_engineDialog->Result();
        m_engineDialog.reset();
        if (!paths.empty())
        {
            const bool hadValidDefault = m_settings.HasValidDefaultEngineExecutablePath();
            if (m_settings.AddEngineExecutablePath(paths.front()))
            {
                if (!hadValidDefault)
                    m_settings.SetDefaultEngineExecutablePath(paths.front());
                m_settings.Save();
                RefreshInstallViews();
                m_error.clear();
                m_status.clear();
            }
            else
            {
                m_error = Tr(LauncherTextKey::InvalidEngineExecutable);
            }
        }
    }

    if (m_relocateProjectDialog && m_relocateProjectDialog->Ready(0))
    {
        changed = true;
        const auto paths = m_relocateProjectDialog->Result();
        m_relocateProjectDialog.reset();
        if (!paths.empty())
            RelocateProject(m_relocateProjectPath, paths.front());
        m_relocateProjectPath.clear();
    }

    if (m_relocateInstallDialog && m_relocateInstallDialog->Ready(0))
    {
        changed = true;
        const auto paths = m_relocateInstallDialog->Result();
        m_relocateInstallDialog.reset();
        if (!paths.empty())
        {
            if (m_settings.RelocateEngineExecutablePath(m_relocateInstallPath, paths.front()) && m_settings.Save())
            {
                RefreshInstallViews();
                m_error.clear();
                m_status.clear();
            }
            else
            {
                m_error = Tr(LauncherTextKey::InvalidEngineExecutable);
            }
        }
        m_relocateInstallPath.clear();
    }

    if (m_projectCreation.valid() &&
        m_projectCreation.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        changed = true;
        const auto result = m_projectCreation.get();
        m_creationInProgress = false;
        if (result.success)
        {
            RegisterProject(result.projectPath.string());
            SelectProject(result.projectPath.string());
            m_view = View::Projects;
            m_error.clear();
            m_status = Tr(LauncherTextKey::ProjectCreated);
        }
        else
        {
            m_error = Tr(result.messageKey);
            if (!result.detail.empty())
                m_error += " " + result.detail;
            m_status.clear();
        }
    }
    return changed;
}

ProjectCreationConfig LauncherPanel::BuildProjectCreationConfig() const
{
    ProjectCreationConfig config;
    config.projectName = m_newName;
    config.projectLocation = m_newLocation;
    if (m_newLocationDraftActive)
    {
        const std::filesystem::path destination(m_newLocationDraft);
        const std::filesystem::path expected = std::filesystem::path(m_newLocation) / m_newName;
        if (destination.filename().empty() || destination.parent_path().empty() ||
            !Platform::ArePathsEquivalent(destination, expected))
            config.projectLocation.clear();
    }
    config.editorExecutablePath = m_newEditorPath;
    config.windowWidth = 0;
    config.windowHeight = 0;
    const auto parseDimension = [](const std::string& text, int& value)
    {
        char* end = nullptr;
        const long parsed = std::strtol(text.c_str(), &end, 10);
        if (text.empty() || end == nullptr || *end != '\0' || parsed <= 0 || parsed > 16384)
            return false;
        value = static_cast<int>(parsed);
        return true;
    };
    (void)parseDimension(m_newWidthText, config.windowWidth);
    (void)parseDimension(m_newHeightText, config.windowHeight);
    config.vsync = m_newVsync;
    config.multiSampling = m_newMultisampling;
    config.sampleCount = m_newSampleCount;
    const auto& backends = LauncherBackendChoices();
    if (!backends.empty())
        config.selectedBackend = backends[static_cast<size_t>((std::max)(0, m_newBackendIndex)) % backends.size()];
    if (const auto* projectTemplate = GetSelectedTemplate())
        config.templateId = projectTemplate->id;
    return config;
}

const ProjectTemplate* LauncherPanel::GetSelectedTemplate() const
{
    const auto& templates = m_templates.GetTemplates();
    if (m_newTemplateIndex < 0 || m_newTemplateIndex >= static_cast<int>(templates.size()))
        return nullptr;
    return &templates[static_cast<size_t>(m_newTemplateIndex)];
}

void LauncherPanel::CreateProject()
{
    if (m_creationInProgress)
        return;
    const auto* selectedTemplate = GetSelectedTemplate();
    const auto config = BuildProjectCreationConfig();
    const auto validation = ProjectCreationService::Validate(config, selectedTemplate);
    if (!validation.ok)
    {
        m_error = Tr(validation.messageKey);
        m_status.clear();
        return;
    }

    const ProjectTemplate templateCopy = *selectedTemplate;
    m_error.clear();
    m_status = Tr(LauncherTextKey::CreatingProject);
    m_creationInProgress = true;
    try
    {
        m_projectCreation = std::async(std::launch::async, [config, templateCopy]
        {
            return ProjectCreationService::Create(config, templateCopy);
        });
    }
    catch (const std::exception& exception)
    {
        m_creationInProgress = false;
        m_error = std::string(Tr(LauncherTextKey::ProjectCreateFailed)) + " " + exception.what();
        m_status.clear();
    }
}

void LauncherPanel::SaveWindowPreferences(const float width, const float height)
{
    const bool maximized = m_window != nullptr && m_window->IsMaximized();
    const int currentWidth = static_cast<int>(std::lround(width));
    const int currentHeight = static_cast<int>(std::lround(height));
    if (!maximized && (currentWidth != m_lastWindowWidth || currentHeight != m_lastWindowHeight))
    {
        m_lastWindowWidth = currentWidth;
        m_lastWindowHeight = currentHeight;
        m_windowPreferencesDirty = true;
        m_lastWindowResize = std::chrono::steady_clock::now();
    }
    if (maximized != m_lastWindowMaximized)
    {
        m_lastWindowMaximized = maximized;
        m_windowPreferencesDirty = true;
        m_lastWindowResize = std::chrono::steady_clock::now();
    }
    if (!m_windowPreferencesDirty ||
        std::chrono::steady_clock::now() - m_lastWindowResize < std::chrono::milliseconds(500))
    {
        return;
    }
    m_settings.SetWindowGeometry(m_lastWindowWidth, m_lastWindowHeight, m_lastWindowMaximized);
    m_settings.Save();
    m_windowPreferencesDirty = false;
}

void LauncherPanel::BuildFlexShell(UI::UIElement& root, const float width, const float height)
{
    auto* pageHost = root.FindByName("hub-page-host");
    auto* statusTextElement = root.FindByName("hub-status-text");
    if (pageHost == nullptr || statusTextElement == nullptr)
        return;

    BuildFlexNavigation(root);
    const float pageWidth = (std::max)(1.0f, width - LauncherDesign::kSidebarWidth);
    const float pageHeight = (std::max)(1.0f, height - LauncherDesign::kStatusBarHeight);
    switch (m_view)
    {
    case View::Projects:
        BuildProjectsPageDocument(*pageHost, pageWidth, pageHeight);
        break;
    case View::Installs:
        BuildInstallsPageDocument(*pageHost, pageWidth, pageHeight);
        break;
    case View::Templates:
        BuildTemplatesPageDocument(*pageHost, pageWidth, pageHeight);
        break;
    case View::NewProject:
        BuildNewProjectPageDocument(*pageHost, pageWidth, pageHeight);
        break;
    case View::Settings:
        BuildSettingsPageDocument(*pageHost, pageWidth, pageHeight);
        break;
    }

    const auto installedEditor = std::find_if(m_installViews.begin(), m_installViews.end(),
        [](const LauncherInstallView& install) { return install.isValid; });
    std::string statusText;
    if (!m_error.empty())
    {
        statusText = m_error;
    }
    else if (!m_status.empty())
    {
        statusText = m_status;
    }
    else if (installedEditor != m_installViews.end())
    {
        const auto& version = installedEditor->versionLabel;
        statusText = std::string(Tr(LauncherTextKey::InstalledEditor)) + ": " +
            (version.empty() ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : version);
    }
    else
    {
        statusText = Tr(LauncherTextKey::NoInstalledVersions);
    }
    const bool statusNeedsAttention = !m_error.empty() ||
        (m_status.empty() && installedEditor == m_installViews.end());
    const UI::UiTextureId statusIcon = statusNeedsAttention
        ? m_actionIcons.statusWarning : m_actionIcons.statusValid;
    BindHubText(root, "hub-status-text", std::move(statusText));
    if (auto* statusLabel = dynamic_cast<UI::Label*>(statusTextElement))
    {
        statusLabel->RemoveClass("is-warning");
        statusLabel->RemoveClass("is-error");
        statusLabel->RemoveClass("is-success");
        statusLabel->AddClass(!m_error.empty() ? "is-error" :
            (statusNeedsAttention ? "is-warning" : "is-success"));
    }
    BindHubImage(root, "hub-status-icon", statusIcon, 24u, 24u,
        !m_error.empty() ? LauncherDesign::kColorError :
        (statusNeedsAttention ? LauncherDesign::kColorWarning : LauncherDesign::kColorSuccess));
#ifdef NLS_ENGINE_VERSION_STRING
    const std::string hubVersion = std::string("Nullus Hub ") + NLS_ENGINE_VERSION_STRING;
#else
    const std::string hubVersion = "Nullus Hub";
#endif
    BindHubText(root, "hub-status-version", hubVersion);
}

void LauncherPanel::BuildFlexNavigation(UI::UIElement& parent)
{
    BindHubImage(parent, "hub-sidebar-logo", m_brandTexture, m_brandTextureWidth, m_brandTextureHeight);
    BindHubText(parent, "hub-sidebar-title", Tr(LauncherTextKey::LauncherTitle));
#ifdef NLS_ENGINE_VERSION_STRING
    const std::string versionText = std::string("v") + NLS_ENGINE_VERSION_STRING;
#else
    const std::string versionText = "v1.0.0";
#endif
    BindHubText(parent, "hub-sidebar-version", versionText);

    for (const auto& entry : GetLauncherNavigationEntries())
    {
        View view = View::Projects;
        LauncherTextKey labelKey = LauncherTextKey::ProjectsTitle;
        UI::UiTextureId icon{};
        const char* id = "projects";
        switch (entry.item)
        {
        case LauncherNavigationItem::Projects:
            view = View::Projects;
            labelKey = LauncherTextKey::ProjectsTitle;
            icon = m_projectsIcon;
            id = "projects";
            break;
        case LauncherNavigationItem::Installs:
            view = View::Installs;
            labelKey = LauncherTextKey::Installs;
            icon = m_installsIcon;
            id = "installs";
            break;
        case LauncherNavigationItem::Templates:
            view = View::Templates;
            labelKey = LauncherTextKey::TemplatesTitle;
            icon = m_actionIcons.templates;
            id = "templates";
            break;
        case LauncherNavigationItem::Settings:
            view = View::Settings;
            labelKey = LauncherTextKey::Settings;
            icon = m_settingsIcon;
            id = "settings";
            break;
        }
        const bool selected = m_view == view || (view == View::Projects && m_view == View::NewProject);
        auto* item = dynamic_cast<UI::Button*>(parent.FindByName("hub-nav-" + std::string(id)));
        if (item == nullptr)
            continue;
        item->SetFocusable(true);
        if (selected)
            item->AddClass("selected");
        else
            item->RemoveClass("selected");
        SetUiClass(parent.FindByName("hub-nav-" + std::string(id) + "-accent"), "selected", selected);
        if (auto* label = dynamic_cast<UI::Label*>(parent.FindByName("hub-nav-" + std::string(id) + "-label")))
            label->SetText(Tr(labelKey));
        BindHubImage(parent, "hub-nav-" + std::string(id) + "-icon", icon, 64u, 64u,
            selected ? LauncherDesign::kColorText : LauncherDesign::kColorTextSecondary);
        item->AddEventListener(UI::UIEventType::Click, [this, view](UI::UIEvent& event)
        {
            m_view = view;
            m_error.clear();
            event.StopPropagation();
        });
    }
}

void LauncherPanel::BuildFlexProjectsPage(UI::UIElement& parent, const float width, const float height)
{
    auto page = MakeFlexPanel("projects-page", UI::UIStackDirection::Vertical,
        width, height, 1.0f, 0.0f, {}, LauncherDesign::kColorMain);
    page->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
    {
        if (!m_openProjectMenu.empty())
            m_openProjectMenu.clear();
    });
    auto header = MakeFlexPanel("projects-page-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kPageHeaderHeight, 0.0f, 16.0f, { LauncherDesign::kPagePadding, 10.0f },
        LauncherDesign::kColorMain, UI::UIJustify::SpaceBetween);
    auto headerLayout = header->GetLayout();
    headerLayout.paddingEdgeMask = 0x0fu;
    headerLayout.paddingEdges = { LauncherDesign::kPageHeaderLeadingPadding, 21.0f,
        LauncherDesign::kPagePadding, 10.0f };
    header->SetLayout(headerLayout);
    auto title = MakeFlexPanel("projects-page-heading", UI::UIStackDirection::Vertical,
        0.0f, 60.0f, 1.0f, 3.0f, {});
    title->AddChild(MakeHubLabel("projects-page-title", Tr(LauncherTextKey::ProjectsTitle),
        30u, LauncherDesign::kColorText, 0.0f, 36.0f));
    title->AddChild(MakeHubLabel("projects-page-subtitle", Tr(LauncherTextKey::ProjectsSubtitle),
        16u, LauncherDesign::kColorTextSecondary, 0.0f, 24.0f));
    header->AddChild(std::move(title));

    const float actionGap = LauncherDesign::kGapSmall;
    const float actionsWidth = LauncherDesign::kProjectHeaderOpenButtonWidth + actionGap +
        LauncherDesign::kProjectHeaderNewButtonWidth;
    auto actions = MakeFlexPanel("projects-page-actions", UI::UIStackDirection::Horizontal,
        actionsWidth, 44.0f, 0.0f, actionGap, {});
    auto actionsLayout = actions->GetLayout();
    actionsLayout.marginEdgeMask = 1u << 1u;
    actionsLayout.marginEdges.y = 9.0f;
    actions->SetLayout(actionsLayout);
    actions->AddChild(MakeHubIconTextButton("projects-open-existing",
        std::string(Tr(LauncherTextKey::OpenProject)) + "...", [this]
    {
        AddExistingProject();
    }, m_actionIcons.openFolder, LauncherDesign::kProjectHeaderOpenButtonWidth,
        44.0f, LauncherDesign::kColorControl, Tr(LauncherTextKey::OpenProject)));
    actions->AddChild(MakeHubIconTextButton("projects-new", Tr(LauncherTextKey::NewProject), [this]
    {
        m_view = View::NewProject;
        m_error.clear();
    }, m_actionIcons.add, LauncherDesign::kProjectHeaderNewButtonWidth,
        44.0f, LauncherDesign::kColorAccent, Tr(LauncherTextKey::NewProject)));
    header->AddChild(std::move(actions));
    page->AddChild(std::move(header));

    constexpr float recentFilterWidth = LauncherDesign::kProjectRecentFilterWidth;
    constexpr float allProjectsFilterWidth = LauncherDesign::kProjectAllFilterWidth;
    constexpr float starredFilterWidth = LauncherDesign::kProjectStarredFilterWidth;
    const float filterWidths = recentFilterWidth + allProjectsFilterWidth + starredFilterWidth;
    constexpr float viewButtonGap = 4.0f;
    const float viewGroupWidth = 2.0f * LauncherDesign::kProjectViewToggleWidth + viewButtonGap;
    const float toolbarGapWidth = 4.0f * LauncherDesign::kGapSmall + viewGroupWidth +
        LauncherDesign::kProjectSearchViewGap - LauncherDesign::kGapSmall;
    const float availableSearchWidth = (std::max)(0.0f,
        width - 2.0f * LauncherDesign::kPagePadding - filterWidths - toolbarGapWidth);
    const float searchWidth = (std::min)(LauncherDesign::kProjectSearchWidth, availableSearchWidth);
    auto toolbar = MakeFlexPanel("projects-toolbar", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kToolbarHeight, 0.0f, LauncherDesign::kGapSmall,
        { LauncherDesign::kPagePadding, 5.0f },
        LauncherDesign::kColorMain);
    const auto addFilter = [&](const char* id, const std::string& label, const ProjectFilter filter,
        const float buttonWidth, const float labelWidth, const UI::UiTextureId icon, const int badgeCount)
    {
        const bool selected = m_projectFilter == filter;
        auto tab = MakeFlexPanel(std::string(id) + "-tab", UI::UIStackDirection::Vertical,
            buttonWidth, 54.0f, 0.0f, 0.0f, {}, LauncherDesign::kColorMain);
        auto button = MakeHubButton(id, {}, [this, filter]
        {
            m_projectFilter = filter;
            m_error.clear();
        }, buttonWidth, 52.0f, LauncherDesign::kColorMain);
        button->SetTooltip(label);
        button->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
            buttonWidth, 52.0f, 0.0f, LauncherDesign::kProjectFilterItemGap,
            { 12.0f, 0.0f }, UI::UIAlign::Center, UI::UIJustify::Center));
        auto buttonLayout = button->GetLayout();
        buttonLayout.paddingEdgeMask = 0x0fu;
        buttonLayout.paddingEdges = { 12.0f, 0.0f, 8.0f, 0.0f };
        button->SetLayout(buttonLayout);
        if (icon.IsValid())
            button->AddChild(MakeHubImage("projects-filter-icon", icon, 24u, 24u,
                LauncherDesign::kProjectFilterIconSize, LauncherDesign::kProjectFilterIconSize,
                selected ? LauncherDesign::kColorText : LauncherDesign::kColorTextSecondary));
        button->AddChild(MakeHubLabel("projects-filter-label", label, 16u,
            selected ? LauncherDesign::kColorText : LauncherDesign::kColorTextSecondary,
            labelWidth, 26.0f));
        if (badgeCount >= 0)
        {
            auto badge = MakeFlexPanel("projects-filter-count", UI::UIStackDirection::Horizontal,
                LauncherDesign::kProjectFilterBadgeWidth, 22.0f, 0.0f, 0.0f, {},
                LauncherDesign::kColorBadge, UI::UIJustify::Center);
            badge->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
                LauncherDesign::kProjectFilterBadgeWidth, 22.0f, 0.0f, 0.0f, {},
                UI::UIAlign::Center, UI::UIJustify::Center));
            badge->SetCornerRadius(10.0f);
            auto badgeLabel = MakeHubLabel("projects-filter-count-label", std::to_string(badgeCount),
                12u, LauncherDesign::kColorText, LauncherDesign::kProjectFilterBadgeWidth, 22.0f);
            auto badgeLabelStyle = badgeLabel->GetStyle();
            badgeLabelStyle.textAlign = UI::UITextAlign::Center;
            badgeLabel->SetStyle(badgeLabelStyle);
            badge->AddChild(std::move(badgeLabel));
            button->AddChild(std::move(badge));
        }
        tab->AddChild(std::move(button));
        auto underline = MakeFlexPanel(std::string(id) + "-underline", UI::UIStackDirection::Horizontal,
            buttonWidth, 2.0f, 0.0f, 0.0f, {},
            selected ? LauncherDesign::kColorAccent : Maths::Color{ 0.0f, 0.0f, 0.0f, 0.0f });
        tab->AddChild(std::move(underline));
        toolbar->AddChild(std::move(tab));
    };
    const auto& recentProjects = m_settings.GetHubPreferences().recentProjects;
    const size_t recentProjectCount = recentProjects.empty() ? m_projects.size() : recentProjects.size();
    const std::string recentLabel(Tr(LauncherTextKey::RecentProjects));
    addFilter("projects-filter-recent", recentLabel, ProjectFilter::Recent,
        recentFilterWidth, LauncherDesign::kProjectRecentFilterLabelWidth, {},
        static_cast<int>(recentProjectCount));
    addFilter("projects-filter-all", Tr(LauncherTextKey::AllProjects), ProjectFilter::All,
        allProjectsFilterWidth, LauncherDesign::kProjectAllFilterLabelWidth, {}, -1);
    addFilter("projects-filter-starred", Tr(LauncherTextKey::StarredProjects),
        ProjectFilter::Starred, starredFilterWidth, LauncherDesign::kProjectStarredFilterLabelWidth,
        m_actionIcons.starOutline, -1);

    auto toolbarSpacer = MakeFlexPanel("projects-toolbar-spacer", UI::UIStackDirection::Horizontal,
        0.0f, 44.0f, 1.0f);
    toolbar->AddChild(std::move(toolbarSpacer));
    auto searchGroup = MakeFlexPanel("projects-search-group", UI::UIStackDirection::Horizontal,
        searchWidth, 44.0f, 0.0f, LauncherDesign::kGapSmall,
        { 12.0f, 0.0f }, LauncherDesign::kColorControl);
    auto searchGroupLayout = searchGroup->GetLayout();
    searchGroupLayout.align = UI::UIAlign::Center;
    searchGroup->SetLayout(searchGroupLayout);
    searchGroup->SetCornerRadius(4.0f);
    auto searchStyle = searchGroup->GetStyle();
    searchStyle.borderWidth = 1.0f;
    searchStyle.borderColor = LauncherDesign::kColorBorder;
    searchGroup->SetStyle(searchStyle);
    if (m_searchIcon.IsValid())
        searchGroup->AddChild(MakeHubImage("projects-search-icon", m_searchIcon, 24u, 24u,
            20.0f, 20.0f,
            LauncherDesign::kColorTextSecondary));
    auto search = MakeHubField("projects-search", m_search, Tr(LauncherTextKey::ProjectsSearchHint),
        [this](const std::string_view text) { m_search.assign(text); }, 0.0f, 1.0f);
    search->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
    search->SetCornerRadius(0.0f);
    search->SetTooltip(Tr(LauncherTextKey::ProjectsSearchHint));
    searchGroup->AddChild(std::move(search));
    toolbar->AddChild(std::move(searchGroup));

    auto viewButtons = MakeFlexPanel("projects-view-toggle", UI::UIStackDirection::Horizontal,
        viewGroupWidth, 44.0f, 0.0f, viewButtonGap, {});
    auto viewButtonsLayout = viewButtons->GetLayout();
    viewButtonsLayout.align = UI::UIAlign::Center;
    viewButtonsLayout.marginEdgeMask = 1u << 0u;
    viewButtonsLayout.marginEdges.x = LauncherDesign::kProjectSearchViewGap - LauncherDesign::kGapSmall;
    viewButtons->SetLayout(viewButtonsLayout);
    viewButtons->AddChild(MakeHubIconButton("projects-list-view", m_actionIcons.listView, [this]
    {
        m_openProjectMenu.clear();
        m_showProjectGrid = false;
    }, LauncherDesign::kProjectViewToggleWidth,
        m_showProjectGrid ? LauncherDesign::kColorMain : LauncherDesign::kColorHover,
        Tr(LauncherTextKey::ViewAsList), LauncherDesign::kColorTextSecondary));
    viewButtons->AddChild(MakeHubIconButton("projects-grid-view", m_actionIcons.gridView, [this]
    {
        m_openProjectMenu.clear();
        m_showProjectGrid = true;
    }, LauncherDesign::kProjectViewToggleWidth,
        m_showProjectGrid ? LauncherDesign::kColorHover : LauncherDesign::kColorMain,
        Tr(LauncherTextKey::ViewAsGrid), LauncherDesign::kColorTextSecondary));
    toolbar->AddChild(std::move(viewButtons));
    page->AddChild(std::move(toolbar));

    auto visibleProjects = SortedProjects();
    const float reservedHeight = LauncherDesign::kPageHeaderHeight + LauncherDesign::kToolbarHeight;
    const float bodyHeight = (std::max)(1.0f, height - reservedHeight);
    if (visibleProjects.empty())
    {
        auto empty = MakeFlexPanel("projects-empty-state", UI::UIStackDirection::Vertical,
            width, bodyHeight, 1.0f, 10.0f, { 32.0f, 24.0f }, LauncherDesign::kColorMain,
            UI::UIJustify::Center);
        empty->SetLayout(FlexContainerLayout(UI::UIStackDirection::Vertical, width, bodyHeight, 1.0f,
            10.0f, { 32.0f, 24.0f }, UI::UIAlign::Center, UI::UIJustify::Center));
        const bool anyProjects = !m_projects.empty();
        empty->AddChild(MakeHubLabel("projects-empty-title",
            anyProjects ? Tr(LauncherTextKey::NoMatchTemplate) : Tr(LauncherTextKey::NoProjects),
            21u, LauncherDesign::kColorText, width * 0.6f, 32.0f));
        empty->AddChild(MakeHubLabel("projects-empty-description", Tr(LauncherTextKey::EmptyStateDescription),
            14u, LauncherDesign::kColorTextSecondary, width * 0.6f, 42.0f));
        if (!anyProjects)
        {
            auto emptyActions = MakeFlexPanel("projects-empty-actions", UI::UIStackDirection::Horizontal,
                0.0f, LauncherDesign::kControlHeight, 0.0f, 8.0f, {});
            emptyActions->AddChild(MakeHubButton("projects-empty-open", Tr(LauncherTextKey::OpenExistingProject), [this]
            {
                AddExistingProject();
            }, 174.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorControl));
            emptyActions->AddChild(MakeHubButton("projects-empty-new", Tr(LauncherTextKey::NewProject), [this]
            {
                m_view = View::NewProject;
                m_error.clear();
            }, 136.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorAccent));
            empty->AddChild(std::move(emptyActions));
        }
        page->AddChild(std::move(empty));
        parent.AddChild(std::move(page));
        return;
    }

    constexpr float rowPaddingX = LauncherDesign::kProjectRowHorizontalPadding;
    constexpr float rowSpacing = LauncherDesign::kProjectListColumnGap;
    constexpr float rowIconTileSize = LauncherDesign::kProjectRowIconTileSize;
    constexpr float rowStarWidth = LauncherDesign::kProjectFavoriteButtonWidth;
    const float rowWidth = width - 2.0f * LauncherDesign::kPagePadding;
    const float rowInnerWidth = (std::max)(0.0f, rowWidth - 2.0f * rowPaddingX);
    const auto projectColumns = LauncherDesign::CalculateProjectColumns(rowInnerWidth);

    auto listHeader = MakeFlexPanel("projects-list-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kListHeaderHeight, 0.0f, rowSpacing,
        { LauncherDesign::kPagePadding + rowPaddingX, 2.0f },
        LauncherDesign::kColorMain);
    const auto addSortHeader = [&](const char* id, const LauncherTextKey labelKey,
        const SortColumn column, const float columnWidth, const float labelWidth,
        const float grow = 0.0f, const float textIndent = 0.0f)
    {
            const bool isActiveSort = m_sort == column;
            auto button = MakeHubButton(id, {}, [this, column] { ToggleSort(column); },
            columnWidth, LauncherDesign::kListHeaderHeight - 4.0f, LauncherDesign::kColorMain);
            button->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal, columnWidth,
                LauncherDesign::kListHeaderHeight - 4.0f, grow, 6.0f,
                { textIndent, 0.0f }, UI::UIAlign::Center, UI::UIJustify::Start));
        button->SetTooltip(Tr(labelKey));
            button->AddChild(MakeHubLabel("projects-header-label", Tr(labelKey),
                15u, LauncherDesign::kColorTextSecondary, labelWidth, 24.0f));
            if (isActiveSort)
                button->AddChild(MakeHubLabel("projects-sort-indicator", m_sortAscending ? "▲" : "▼",
                    14u, LauncherDesign::kColorAccent, 16.0f, 24.0f));
        listHeader->AddChild(std::move(button));
    };
    addSortHeader("projects-col-name", LauncherTextKey::Name, SortColumn::Name,
        projectColumns.name, LauncherDesign::kProjectNameHeaderLabelWidth);
    addSortHeader("projects-col-editor", LauncherTextKey::EditorVersion, SortColumn::EditorVersion,
        projectColumns.editor, LauncherDesign::kProjectEditorHeaderLabelWidth);
    addSortHeader("projects-col-modified", LauncherTextKey::Modified, SortColumn::Modified,
        projectColumns.modified, LauncherDesign::kProjectModifiedHeaderLabelWidth);
    auto pathHeader = MakeFlexPanel("projects-col-path-header", UI::UIStackDirection::Horizontal,
        projectColumns.path, LauncherDesign::kListHeaderHeight - 4.0f, 0.0f, 0.0f, {},
        LauncherDesign::kColorMain);
    pathHeader->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
        projectColumns.path, LauncherDesign::kListHeaderHeight - 4.0f, 0.0f, 0.0f, {},
        UI::UIAlign::Center, UI::UIJustify::Start));
    pathHeader->AddChild(MakeHubLabel("projects-col-path", Tr(LauncherTextKey::ProjectPath), 15u,
        LauncherDesign::kColorTextSecondary, projectColumns.path, 24.0f));
    listHeader->AddChild(std::move(pathHeader));
    listHeader->AddChild(MakeHubLabel("projects-col-actions", "", 13u,
        LauncherDesign::kColorTextSecondary, LauncherDesign::kProjectActionsColumnWidth,
        LauncherDesign::kListHeaderHeight - 4.0f));
    page->AddChild(std::move(listHeader));

    const float listHeight = (std::max)(1.0f, bodyHeight - LauncherDesign::kListHeaderHeight);
    auto list = std::make_unique<UI::ScrollView>("projects-list");
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.size = { width, listHeight };
    scrollOptions.region.parentExtent = { width, listHeight };
    scrollOptions.region.fill = UI::UIScrollFill::Both;
    scrollOptions.region.padding = m_showProjectGrid
        ? Maths::Vector2{ LauncherDesign::kPagePadding, LauncherDesign::kGapSmall }
        : Maths::Vector2{ 0.0f, 9.0f };
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    list->Synchronize(scrollOptions);
    auto listLayout = list->GetLayout();
    listLayout.align = UI::UIAlign::Stretch;
    listLayout.flexShrink = 1.0f;
    list->SetLayout(listLayout);

    constexpr float gridGap = 12.0f;
    constexpr float gridMinimumCardWidth = 280.0f;
    constexpr float gridCardHeight = 112.0f;
    const float gridContentWidth = (std::max)(1.0f, width - 2.0f * LauncherDesign::kPagePadding);
    const size_t gridColumnCount = (std::max)(size_t{ 1u }, static_cast<size_t>(
        (gridContentWidth + gridGap) / (gridMinimumCardWidth + gridGap)));
    const float gridCardWidth = (gridContentWidth - gridGap * static_cast<float>(gridColumnCount - 1u)) /
        static_cast<float>(gridColumnCount);
    const size_t gridRowCount = (visibleProjects.size() + gridColumnCount - 1u) / gridColumnCount;
    const float gridBaseHeight = gridGap + static_cast<float>(gridRowCount) * (gridCardHeight + gridGap);
    float contentHeight = m_showProjectGrid ? gridBaseHeight : 12.0f;
    std::unique_ptr<UI::UIElement> grid;
    UI::UIElement* projectItems = list.get();
    if (m_showProjectGrid)
    {
        grid = MakeFlexPanel("projects-grid", UI::UIStackDirection::Horizontal,
            gridContentWidth, contentHeight, 0.0f, gridGap, {});
        auto gridLayout = grid->GetLayout();
        gridLayout.wrap = UI::UIFlexWrap::Wrap;
        gridLayout.spacing = gridGap;
        gridLayout.alignContent = UI::UIAlign::Start;
        grid->SetLayout(gridLayout);
        projectItems = grid.get();
    }
    for (size_t index = 0; index < visibleProjects.size(); ++index)
    {
        const auto& project = visibleProjects[index];
        const auto inspection = ProjectRegistry::Inspect(project);
        const bool valid = inspection.state == ProjectRecordState::Valid;
        const bool selected = project == m_selectedProject;
        const bool favorite = m_settings.IsProjectFavorite(project);
        const Maths::Color rowBackground = selected ? LauncherDesign::kColorSelected : LauncherDesign::kColorMain;
        const std::string rowId = "project-row-" + std::to_string(index);
        if (m_showProjectGrid)
        {
            auto card = MakeFlexPanel(rowId, UI::UIStackDirection::Vertical,
                gridCardWidth, gridCardHeight, 0.0f, 8.0f,
                { 12.0f, 10.0f }, rowBackground);
            card->SetCornerRadius(5.0f);
            auto cardStyle = card->GetStyle();
            cardStyle.borderWidth = 1.0f;
            cardStyle.borderColor = LauncherDesign::kColorBorder;
            if (selected)
            {
                cardStyle.borderLeftWidth = 3.0f;
                cardStyle.borderLeftWidthSpecified = true;
                cardStyle.borderLeftColor = LauncherDesign::kColorAccent;
            }
            card->SetStyle(cardStyle);
            card->SetInteractive(true);
            card->AddEventListener(UI::UIEventType::Click, [this, project](UI::UIEvent& event)
            {
                const auto now = std::chrono::steady_clock::now();
                const bool doubleClick = m_lastClickedProject == project &&
                    now - m_lastProjectClick < std::chrono::milliseconds(500);
                m_lastClickedProject = project;
                m_lastProjectClick = now;
                m_openProjectMenu.clear();
                SelectProject(project);
                if (doubleClick)
                    OpenProject(project);
                event.StopPropagation();
            });
            card->AddEventListener(UI::UIEventType::ContextMenu, [this, project](UI::UIEvent& event)
            {
                SelectProject(project);
                m_openProjectMenu = project;
                m_projectMenuAnchor = {
                    event.position.x - LauncherDesign::kSidebarWidth,
                    event.position.y
                };
                event.StopPropagation();
            });

            auto cardHeading = MakeFlexPanel("project-card-heading", UI::UIStackDirection::Horizontal,
                gridCardWidth - 24.0f, 54.0f, 0.0f, 8.0f, {});
            auto iconTile = MakeFlexPanel("project-card-icon-tile", UI::UIStackDirection::Horizontal,
                LauncherDesign::kProjectRowIconTileSize, LauncherDesign::kProjectRowIconTileSize,
                0.0f, 0.0f, {}, LauncherDesign::kColorControl, UI::UIJustify::Center);
            iconTile->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
                LauncherDesign::kProjectRowIconTileSize, LauncherDesign::kProjectRowIconTileSize,
                0.0f, 0.0f, {}, UI::UIAlign::Center, UI::UIJustify::Center));
            iconTile->SetCornerRadius(7.0f);
            if (m_projectsIcon.IsValid())
                iconTile->AddChild(MakeHubImage("project-card-icon", m_projectsIcon, 64u, 64u,
                    22.0f, 22.0f, selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary));
            cardHeading->AddChild(std::move(iconTile));
            auto cardDetails = MakeFlexPanel("project-card-details", UI::UIStackDirection::Vertical,
                0.0f, 46.0f, 1.0f, 2.0f, {});
            auto cardName = MakeHubLabel("project-card-name", ProjectDisplayName(project), 14u,
                LauncherDesign::kColorText, 0.0f, 20.0f);
            cardName->SetTooltip(project);
            cardDetails->AddChild(std::move(cardName));
            const std::string cardSubtitle = project + "  •  " + ProjectStateText(project);
            auto cardPath = MakeHubLabel("project-card-path", cardSubtitle, 11u,
                valid ? LauncherDesign::kColorTextSecondary : LauncherDesign::kColorWarning, 0.0f, 20.0f);
            cardPath->SetTooltip(project);
            cardDetails->AddChild(std::move(cardPath));
            cardHeading->AddChild(std::move(cardDetails));
            card->AddChild(std::move(cardHeading));

            auto cardFooter = MakeFlexPanel("project-card-footer", UI::UIStackDirection::Horizontal,
                gridCardWidth - 24.0f, 30.0f, 0.0f, 6.0f, {});
            const std::string cardMetadata = GetRelativeTimeString(project) + "  ·  " + ProjectEditorText(project);
            auto metadata = MakeHubLabel("project-card-metadata", cardMetadata, 11u,
                LauncherDesign::kColorTextSecondary, 0.0f, 28.0f, 1.0f);
            metadata->SetTooltip(ReadProjectLastEditorExecutable(project));
            cardFooter->AddChild(std::move(metadata));
            auto cardStar = MakeHubIconButton("project-card-star",
                favorite ? m_actionIcons.starFilled : m_actionIcons.starOutline, [this, project]
                {
                    ToggleProjectFavorite(project);
                }, rowStarWidth, rowBackground,
                Tr(favorite ? LauncherTextKey::UnfavoriteProject : LauncherTextKey::FavoriteProject),
                favorite ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
            cardStar->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
            cardFooter->AddChild(std::move(cardStar));
            auto cardMore = MakeHubIconButton("project-card-more", m_actionIcons.more, [this, project]
            {
                m_openProjectMenu = m_openProjectMenu == project ? std::string{} : project;
            }, LauncherDesign::kProjectMoreButtonWidth, rowBackground, Tr(LauncherTextKey::MoreActions));
            cardMore->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
            cardMore->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event)
            {
                m_projectMenuAnchor = {
                    event.position.x - LauncherDesign::kSidebarWidth,
                    event.position.y
                };
            });
            cardFooter->AddChild(std::move(cardMore));
            card->AddChild(std::move(cardFooter));
            projectItems->AddChild(std::move(card));
        }
        else
        {
            const float rowDetailsWidth = (std::max)(0.0f,
                projectColumns.name - rowIconTileSize - rowSpacing);
            auto row = MakeFlexPanel(rowId, UI::UIStackDirection::Horizontal,
                rowWidth, LauncherDesign::kProjectRowHeight, 0.0f, rowSpacing,
                { rowPaddingX, 4.0f }, rowBackground);
            auto rowLayout = row->GetLayout();
            rowLayout.align = UI::UIAlign::Center;
            rowLayout.marginEdgeMask = 1u << 0u;
            rowLayout.marginEdges.x = LauncherDesign::kPagePadding;
            row->SetLayout(rowLayout);
            row->SetCornerRadius(LauncherDesign::kProjectRowCornerRadius);
            auto rowStyle = row->GetStyle();
            rowStyle.borderWidth = 1.0f;
            rowStyle.borderColor = LauncherDesign::kColorBorder;
            if (selected)
            {
                rowStyle.borderLeftWidth = 3.0f;
                rowStyle.borderLeftWidthSpecified = true;
                rowStyle.borderLeftColor = LauncherDesign::kColorAccent;
            }
            row->SetStyle(rowStyle);
            row->SetInteractive(true);
            row->AddEventListener(UI::UIEventType::Click, [this, project](UI::UIEvent& event)
            {
                const auto now = std::chrono::steady_clock::now();
                const bool doubleClick = m_lastClickedProject == project &&
                    now - m_lastProjectClick < std::chrono::milliseconds(500);
                m_lastClickedProject = project;
                m_lastProjectClick = now;
                m_openProjectMenu.clear();
                SelectProject(project);
                if (doubleClick)
                    OpenProject(project);
                event.StopPropagation();
            });
            row->AddEventListener(UI::UIEventType::ContextMenu, [this, project](UI::UIEvent& event)
            {
                SelectProject(project);
                m_openProjectMenu = project;
                m_projectMenuAnchor = {
                    event.position.x - LauncherDesign::kSidebarWidth,
                    event.position.y
                };
                event.StopPropagation();
            });

            auto nameCell = MakeFlexPanel("project-row-name-cell", UI::UIStackDirection::Horizontal,
                projectColumns.name, LauncherDesign::kProjectRowHeight - 8.0f,
                0.0f, rowSpacing, {});
            auto nameCellLayout = FlexContainerLayout(UI::UIStackDirection::Horizontal,
                projectColumns.name, LauncherDesign::kProjectRowHeight - 8.0f,
                0.0f, rowSpacing, {}, UI::UIAlign::Center, UI::UIJustify::Start);
            nameCell->SetLayout(nameCellLayout);
            auto iconTile = MakeFlexPanel("project-row-icon-tile", UI::UIStackDirection::Horizontal,
                rowIconTileSize, rowIconTileSize, 0.0f, 0.0f, {},
                LauncherDesign::kColorControl, UI::UIJustify::Center);
            iconTile->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
                rowIconTileSize, rowIconTileSize, 0.0f, 0.0f, {},
                UI::UIAlign::Center, UI::UIJustify::Center));
            iconTile->SetCornerRadius(8.0f);
            if (m_projectsIcon.IsValid())
                iconTile->AddChild(MakeHubImage("project-row-icon", m_projectsIcon, 64u, 64u,
                    26.0f, 26.0f, selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary));
            else
                iconTile->AddChild(MakeHubLabel("project-row-icon-fallback", "◇", 22u,
                    LauncherDesign::kColorAccent, 30.0f, 30.0f));
            nameCell->AddChild(std::move(iconTile));

            auto details = MakeFlexPanel("project-row-details", UI::UIStackDirection::Vertical,
                rowDetailsWidth, 48.0f, 0.0f, 2.0f, {}, LauncherDesign::kColorTransparent,
                UI::UIJustify::Center);
            auto name = MakeHubLabel("project-row-name", ProjectDisplayName(project), 16u,
                LauncherDesign::kColorText, rowDetailsWidth, 24.0f);
            name->SetTooltip(project);
            details->AddChild(std::move(name));
            if (!valid)
            {
                auto status = MakeHubLabel("project-row-status", ProjectStateText(project), 12u,
                    LauncherDesign::kColorWarning, rowDetailsWidth, 20.0f);
                status->SetTooltip(ProjectStateText(project));
                details->AddChild(std::move(status));
            }
            nameCell->AddChild(std::move(details));

            row->AddChild(std::move(nameCell));

            auto editorCell = MakeFlexPanel("project-row-editor-cell", UI::UIStackDirection::Horizontal,
                projectColumns.editor, LauncherDesign::kProjectRowHeight - 8.0f, 0.0f, 8.0f, {});
            auto editorCellLayout = editorCell->GetLayout();
            editorCellLayout.align = UI::UIAlign::Center;
            editorCell->SetLayout(editorCellLayout);
            auto star = MakeHubIconButton("project-row-star",
                favorite ? m_actionIcons.starFilled : m_actionIcons.starOutline, [this, project]
            {
                ToggleProjectFavorite(project);
            }, rowStarWidth, rowBackground,
                Tr(favorite ? LauncherTextKey::UnfavoriteProject : LauncherTextKey::FavoriteProject),
                favorite ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
            star->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
            editorCell->AddChild(std::move(star));
            const float editorTextWidth = (std::max)(0.0f,
                projectColumns.editor - rowStarWidth - 8.0f);
            auto editorLabel = MakeHubLabel("project-row-editor", ProjectEditorText(project), 13u,
                LauncherDesign::kColorTextSecondary, editorTextWidth, 24.0f);
            editorLabel->SetTooltip(ReadProjectLastEditorExecutable(project));
            editorCell->AddChild(std::move(editorLabel));
            row->AddChild(std::move(editorCell));

            auto modifiedCell = MakeFlexPanel("project-row-modified-cell", UI::UIStackDirection::Horizontal,
                projectColumns.modified, LauncherDesign::kProjectRowHeight - 8.0f, 0.0f, 0.0f, {});
            auto modifiedCellLayout = modifiedCell->GetLayout();
            modifiedCellLayout.align = UI::UIAlign::Center;
            modifiedCell->SetLayout(modifiedCellLayout);
            auto modifiedLabel = MakeHubLabel("project-row-modified", GetRelativeTimeString(project), 14u,
                LauncherDesign::kColorTextSecondary, projectColumns.modified, 24.0f);
            modifiedLabel->SetTooltip(project);
            modifiedCell->AddChild(std::move(modifiedLabel));
            row->AddChild(std::move(modifiedCell));

            auto pathCell = MakeFlexPanel("project-row-path-cell", UI::UIStackDirection::Vertical,
                projectColumns.path, LauncherDesign::kProjectRowHeight - 8.0f,
                0.0f, 0.0f, {}, LauncherDesign::kColorTransparent, UI::UIJustify::Center);
            auto path = MakeHubLabel("project-row-path", project, 13u,
                LauncherDesign::kColorTextSecondary, projectColumns.path, 24.0f);
            path->SetTooltip(project);
            pathCell->AddChild(std::move(path));
            row->AddChild(std::move(pathCell));

            auto more = MakeHubIconButton("project-row-more", m_actionIcons.more, [this, project]
            {
                m_openProjectMenu = m_openProjectMenu == project ? std::string{} : project;
            }, projectColumns.actions, rowBackground, Tr(LauncherTextKey::MoreActions));
            more->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
            more->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent& event)
            {
                m_projectMenuAnchor = {
                    event.position.x - LauncherDesign::kSidebarWidth,
                    event.position.y
                };
            });
            row->AddChild(std::move(more));
            projectItems->AddChild(std::move(row));
            contentHeight += LauncherDesign::kProjectRowHeight + 8.0f;
        }

    }
    if (grid)
    {
        auto gridLayout = grid->GetLayout();
        gridLayout.size.y = contentHeight;
        grid->SetLayout(gridLayout);
        list->AddChild(std::move(grid));
    }
    list->SetContentExtent({ width, contentHeight });
    page->AddChild(std::move(list));
    if (!m_openProjectMenu.empty())
    {
        const std::string project = m_openProjectMenu;
        const bool valid = ProjectRegistry::Inspect(project).state == ProjectRecordState::Valid;
        const auto validInstalls = GetValidInstalls();
        std::vector<UI::ContextMenuEntrySpec> entries;
        std::vector<std::function<void()>> actions;
        const auto addMenuEntry = [&](std::string label, std::function<void()> action,
            const bool enabled = true, const bool checkable = false, const bool checked = false)
        {
            UI::ContextMenuEntrySpec entry;
            entry.label = std::move(label);
            entry.enabled = enabled;
            entry.checkable = checkable;
            entry.checked = checked;
            entries.push_back(std::move(entry));
            actions.push_back(std::move(action));
        };
        const auto addSeparator = [&]
        {
            UI::ContextMenuEntrySpec entry;
            entry.separator = true;
            entries.push_back(std::move(entry));
            actions.emplace_back();
        };

        addMenuEntry(Tr(LauncherTextKey::OpenProject), [this, project]
        {
            OpenProject(project);
        }, valid && !validInstalls.empty());
        addSeparator();
        std::error_code projectDirectoryError;
        const bool projectDirectoryExists =
            std::filesystem::is_directory(project, projectDirectoryError) && !projectDirectoryError;
        addMenuEntry(Tr(LauncherTextKey::OpenFolder), [this, project]
        {
            OpenFolder(project);
        }, projectDirectoryExists);
        addMenuEntry(Tr(LauncherTextKey::CopyPath), [this, project]
        {
            if (m_window != nullptr && m_window->SetClipboardText(project))
                m_status = Tr(LauncherTextKey::CopyPath);
        });
        if (!valid)
        {
            addMenuEntry(Tr(LauncherTextKey::LocateProject), [this, project]
            {
                m_relocateProjectPath = project;
                m_relocateProjectDialog = std::make_unique<Dialogs::OpenFileDialog>(
                    Tr(LauncherTextKey::LocateProject), project,
                    std::vector<std::string>{ "Nullus project", "*.nullus" });
            });
        }
        addMenuEntry(Tr(LauncherTextKey::RemoveProjectFromHub), [this, project]
        {
            RemoveProjectRecord(project);
        });
        addSeparator();
        addMenuEntry(Tr(LauncherTextKey::ChooseEditorVersion), {}, false);
        if (validInstalls.empty())
        {
            addMenuEntry(Tr(LauncherTextKey::GoToInstalls), [this]
            {
                m_view = View::Installs;
            });
        }
        else
        {
            const auto currentEditor = ReadProjectLastEditorExecutable(project);
            for (const auto& install : validInstalls)
            {
                const std::string version = install.versionLabel.empty()
                    ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel;
                const bool selectedEditor = Platform::ArePathsEquivalent(currentEditor, install.executablePath);
                addMenuEntry(version, [this, project, executable = install.executablePath]
                {
                    AssignProjectEditor(project, executable);
                }, true, true, selectedEditor);
            }
        }

        UI::PanelTreeSizes menuSizes;
        menuSizes.surfaceWidth = width;
        menuSizes.surfaceHeight = height;
        menuSizes.inset = 8.0f;
        menuSizes.labelHeight = 36.0f;
        std::vector<size_t> drawnEntries;
        auto overlay = UI::BuildContextMenuTree(menuSizes, m_projectMenuAnchor.x, m_projectMenuAnchor.y,
            entries, {}, &drawnEntries);
        if (overlay != nullptr)
        {
            overlay->SetInteractive(true);
            const auto closeMenu = [this](UI::UIEvent& event)
            {
                m_openProjectMenu.clear();
                event.StopPropagation();
            };
            overlay->AddEventListener(UI::UIEventType::Click, closeMenu);
            overlay->AddEventListener(UI::UIEventType::ContextMenu, closeMenu);

            const auto& overlayChildren = overlay->GetChildren();
            if (!overlayChildren.empty() && overlayChildren.front() != nullptr)
            {
                const auto& menuRows = overlayChildren.front()->GetChildren();
                const size_t rowCount = std::min(menuRows.size(), drawnEntries.size());
                for (size_t rowIndex = 0u; rowIndex < rowCount; ++rowIndex)
                {
                    const size_t entryIndex = drawnEntries[rowIndex];
                    if (menuRows[rowIndex] == nullptr || entryIndex >= entries.size() ||
                        entryIndex >= actions.size() || entries[entryIndex].separator ||
                        !actions[entryIndex])
                        continue;
                    auto action = actions[entryIndex];
                    menuRows[rowIndex]->AddEventListener(UI::UIEventType::Click,
                        [this, action = std::move(action)](UI::UIEvent& event) mutable
                        {
                            event.StopPropagation();
                            m_openProjectMenu.clear();
                            action();
                        });
                }
            }
            page->AddChild(std::move(overlay));
        }
    }
    parent.AddChild(std::move(page));
}

void LauncherPanel::BuildFlexTemplatesPage(UI::UIElement& parent, const float width, const float height)
{
    EnsureTemplatesLoaded();
    auto page = MakeFlexPanel("templates-page", UI::UIStackDirection::Vertical,
        width, height, 1.0f, 0.0f, {}, LauncherDesign::kColorMain);
    auto header = MakeFlexPanel("templates-page-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kPageHeaderHeight, 0.0f, LauncherDesign::kGapMedium,
        { LauncherDesign::kPagePadding, 10.0f }, LauncherDesign::kColorMain,
        UI::UIJustify::SpaceBetween);
    auto headerLayout = header->GetLayout();
    headerLayout.paddingEdgeMask = 0x0fu;
    headerLayout.paddingEdges = { LauncherDesign::kPageHeaderLeadingPadding, 21.0f,
        LauncherDesign::kPagePadding, 10.0f };
    header->SetLayout(headerLayout);

    auto heading = MakeFlexPanel("templates-page-heading", UI::UIStackDirection::Vertical,
        0.0f, 60.0f, 1.0f, 3.0f, {});
    heading->AddChild(MakeHubLabel("templates-page-title", Tr(LauncherTextKey::TemplatesTitle),
        30u, LauncherDesign::kColorText, 0.0f, 36.0f));
    heading->AddChild(MakeHubLabel("templates-page-subtitle", Tr(LauncherTextKey::TemplatesSubtitle),
        16u, LauncherDesign::kColorTextSecondary, 0.0f, 24.0f));
    header->AddChild(std::move(heading));
    header->AddChild(MakeHubIconTextButton("templates-new-project", Tr(LauncherTextKey::NewProject), [this]
    {
        m_view = View::NewProject;
        m_error.clear();
    }, m_actionIcons.add, LauncherDesign::kProjectHeaderNewButtonWidth, 44.0f,
        LauncherDesign::kColorAccent, Tr(LauncherTextKey::NewProject)));
    page->AddChild(std::move(header));

    const float bodyHeight = (std::max)(1.0f, height - LauncherDesign::kPageHeaderHeight);
    const auto& templates = m_templates.GetTemplates();
    if (templates.empty())
    {
        auto empty = MakeFlexPanel("templates-empty-state", UI::UIStackDirection::Vertical,
            width, bodyHeight, 1.0f, 0.0f, { LauncherDesign::kPagePadding, 0.0f },
            LauncherDesign::kColorMain, UI::UIJustify::Center);
        empty->SetLayout(FlexContainerLayout(UI::UIStackDirection::Vertical, width, bodyHeight,
            1.0f, 0.0f, { LauncherDesign::kPagePadding, 0.0f },
            UI::UIAlign::Center, UI::UIJustify::Center));
        empty->AddChild(MakeHubLabel("templates-empty-label", Tr(LauncherTextKey::TemplatesEmpty),
            16u, LauncherDesign::kColorTextSecondary, width * 0.7f, 32.0f));
        page->AddChild(std::move(empty));
        parent.AddChild(std::move(page));
        return;
    }

    auto list = std::make_unique<UI::ScrollView>("templates-list");
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.size = { width, bodyHeight };
    scrollOptions.region.parentExtent = { width, bodyHeight };
    scrollOptions.region.fill = UI::UIScrollFill::Both;
    scrollOptions.region.padding = { 0.0f, LauncherDesign::kGapSmall };
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    list->Synchronize(scrollOptions);
    auto listLayout = list->GetLayout();
    listLayout.align = UI::UIAlign::Stretch;
    listLayout.flexShrink = 1.0f;
    list->SetLayout(listLayout);

    for (size_t index = 0; index < templates.size(); ++index)
    {
        const auto& projectTemplate = templates[index];
        const bool selected = m_newTemplateIndex == static_cast<int>(index);
        const float rowWidth = width - 2.0f * LauncherDesign::kPagePadding;
        auto row = MakeFlexPanel("template-row-" + std::to_string(index),
            UI::UIStackDirection::Horizontal, rowWidth, 96.0f, 0.0f,
            LauncherDesign::kGapMedium, { 16.0f, 12.0f },
            selected ? LauncherDesign::kColorSelected : LauncherDesign::kColorControl);
        auto rowLayout = row->GetLayout();
        rowLayout.align = UI::UIAlign::Center;
        rowLayout.marginEdgeMask = 1u << 0u;
        rowLayout.marginEdges.x = LauncherDesign::kPagePadding;
        row->SetLayout(rowLayout);
        row->SetCornerRadius(LauncherDesign::kWizardPanelCornerRadius);
        auto rowStyle = row->GetStyle();
        rowStyle.borderWidth = 1.0f;
        rowStyle.borderColor = LauncherDesign::kColorBorder;
        if (selected)
        {
            rowStyle.borderLeftWidth = 3.0f;
            rowStyle.borderLeftWidthSpecified = true;
            rowStyle.borderLeftColor = LauncherDesign::kColorAccent;
        }
        row->SetStyle(rowStyle);
        row->SetInteractive(true);
        row->SetFocusable(true);
        row->SetTooltip(projectTemplate.description);
        row->AddEventListener(UI::UIEventType::Click, [this, index](UI::UIEvent& event)
        {
            m_newTemplateIndex = static_cast<int>(index);
            m_view = View::NewProject;
            m_error.clear();
            event.StopPropagation();
        });

        auto iconTile = MakeFlexPanel("template-row-icon-tile", UI::UIStackDirection::Horizontal,
            48.0f, 48.0f, 0.0f, 0.0f, {}, LauncherDesign::kColorMain,
            UI::UIJustify::Center);
        iconTile->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
            48.0f, 48.0f, 0.0f, 0.0f, {}, UI::UIAlign::Center, UI::UIJustify::Center));
        iconTile->SetCornerRadius(8.0f);
        if (m_projectsIcon.IsValid())
            iconTile->AddChild(MakeHubImage("template-row-icon", m_projectsIcon, 64u, 64u,
                30.0f, 30.0f, selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary));
        row->AddChild(std::move(iconTile));

        auto details = MakeFlexPanel("template-row-details", UI::UIStackDirection::Vertical,
            0.0f, 68.0f, 1.0f, 2.0f, {});
        details->AddChild(MakeHubLabel("template-row-name", projectTemplate.name, 18u,
            LauncherDesign::kColorText, 0.0f, 26.0f));
        details->AddChild(MakeHubLabel("template-row-category", projectTemplate.category, 13u,
            LauncherDesign::kColorTextSecondary, 0.0f, 20.0f));
        if (!projectTemplate.description.empty())
        {
            auto description = MakeHubLabel("template-row-description", projectTemplate.description, 13u,
                LauncherDesign::kColorTextSecondary, 0.0f, 20.0f, 1.0f);
            description->SetTooltip(projectTemplate.description);
            details->AddChild(std::move(description));
        }
        row->AddChild(std::move(details));
        list->AddChild(std::move(row));
    }

    page->AddChild(std::move(list));
    parent.AddChild(std::move(page));
}

Launcher::Launcher(
    std::optional<Render::EGraphicsBackend> backendOverride,
    std::optional<Render::RenderDocSettings> renderDocOverride)
    : m_backendOverride(backendOverride), m_renderDocOverride(renderDocOverride)
{
    SetupContext();
}

void LauncherPanel::BuildFlexInstallsPage(UI::UIElement& parent, const float width, const float height)
{
    auto page = MakeFlexPanel("installs-page", UI::UIStackDirection::Vertical,
        width, height, 1.0f, 0.0f, {}, LauncherDesign::kColorMain);
    auto header = MakeFlexPanel("installs-page-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kPageHeaderHeight, 0.0f, LauncherDesign::kGapMedium,
        { LauncherDesign::kPagePadding, 10.0f }, LauncherDesign::kColorMain, UI::UIJustify::SpaceBetween);
    auto headerLayout = header->GetLayout();
    headerLayout.paddingEdgeMask = 0x0fu;
    headerLayout.paddingEdges = { LauncherDesign::kPageHeaderLeadingPadding, 21.0f,
        LauncherDesign::kPagePadding, 10.0f };
    header->SetLayout(headerLayout);
    auto heading = MakeFlexPanel("installs-page-heading", UI::UIStackDirection::Vertical,
        0.0f, 60.0f, 1.0f, 3.0f, {});
    heading->AddChild(MakeHubLabel("installs-page-title", Tr(LauncherTextKey::Installs),
        30u, LauncherDesign::kColorText, 0.0f, 36.0f));
    heading->AddChild(MakeHubLabel("installs-page-subtitle", Tr(LauncherTextKey::InstallsSubtitle),
        16u, LauncherDesign::kColorTextSecondary, 0.0f, 24.0f));
    header->AddChild(std::move(heading));
    header->AddChild(MakeHubIconTextButton("installs-add-version", Tr(LauncherTextKey::AddVersion), [this]
    {
        m_engineDialog = std::make_unique<Dialogs::OpenFileDialog>(Tr(LauncherTextKey::SelectEngineExecutable),
            "", std::vector<std::string>{ "Executable", std::string(Platform::GetNativeExecutableFilePattern()) });
    }, m_actionIcons.add, 160.0f, 44.0f, LauncherDesign::kColorAccent, Tr(LauncherTextKey::AddVersion)));
    page->AddChild(std::move(header));

    const auto installs = m_settings.GetEngineInstallationViews();
    const float bodyHeight = (std::max)(1.0f, height - LauncherDesign::kPageHeaderHeight);
    if (installs.empty())
    {
        auto empty = MakeFlexPanel("installs-empty-state", UI::UIStackDirection::Vertical,
            width, bodyHeight, 1.0f, LauncherDesign::kGapMedium, { 32.0f, 24.0f }, LauncherDesign::kColorMain,
            UI::UIJustify::Center);
        empty->SetLayout(FlexContainerLayout(UI::UIStackDirection::Vertical, width, bodyHeight, 1.0f,
            LauncherDesign::kGapMedium, { 32.0f, 24.0f }, UI::UIAlign::Center, UI::UIJustify::Center));
        if (m_installsIcon.IsValid())
            empty->AddChild(MakeHubImage("installs-empty-icon", m_installsIcon, 64u, 64u,
                42.0f, 42.0f, LauncherDesign::kColorTextSecondary));
        else
            empty->AddChild(MakeHubLabel("installs-empty-icon-fallback", "↓", 28u,
                LauncherDesign::kColorAccent, 42.0f, 42.0f));
        empty->AddChild(MakeHubLabel("installs-empty-title", Tr(LauncherTextKey::NoInstalledVersions),
            21u, LauncherDesign::kColorText, width * 0.65f, 30.0f));
        empty->AddChild(MakeHubLabel("installs-empty-description", Tr(LauncherTextKey::EngineExecutableHint),
            14u, LauncherDesign::kColorTextSecondary, width * 0.65f, 44.0f));
        empty->AddChild(MakeHubButton("installs-empty-add", Tr(LauncherTextKey::AddVersion), [this]
        {
            m_engineDialog = std::make_unique<Dialogs::OpenFileDialog>(Tr(LauncherTextKey::SelectEngineExecutable),
                "", std::vector<std::string>{ "Executable", std::string(Platform::GetNativeExecutableFilePattern()) });
        }, 146.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorAccent));
        page->AddChild(std::move(empty));
        parent.AddChild(std::move(page));
        return;
    }

    auto listHeader = MakeFlexPanel("installs-list-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kListHeaderHeight, 0.0f, LauncherDesign::kGapSmall,
        { LauncherDesign::kPagePadding, 2.0f }, LauncherDesign::kColorMain);
    listHeader->AddChild(MakeHubLabel("installs-col-version", Tr(LauncherTextKey::EditorVersion), 13u,
        LauncherDesign::kColorTextSecondary, 0.0f, LauncherDesign::kListHeaderHeight - 4.0f, 1.0f));
    listHeader->AddChild(MakeHubLabel("installs-col-status", Tr(LauncherTextKey::Status), 13u,
        LauncherDesign::kColorTextSecondary, 154.0f, LauncherDesign::kListHeaderHeight - 4.0f));
    listHeader->AddChild(MakeHubLabel("installs-col-default", Tr(LauncherTextKey::DefaultEditor), 13u,
        LauncherDesign::kColorTextSecondary, 96.0f, LauncherDesign::kListHeaderHeight - 4.0f));
    listHeader->AddChild(MakeHubLabel("installs-col-actions", "", 13u,
        LauncherDesign::kColorTextSecondary, 244.0f, LauncherDesign::kListHeaderHeight - 4.0f));
    page->AddChild(std::move(listHeader));

    const float listHeight = (std::max)(1.0f, bodyHeight - LauncherDesign::kListHeaderHeight);
    auto list = std::make_unique<UI::ScrollView>("installs-list");
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.size = { width, listHeight };
    scrollOptions.region.parentExtent = { width, listHeight };
    scrollOptions.region.fill = UI::UIScrollFill::Both;
    scrollOptions.region.padding = { LauncherDesign::kPagePadding, 6.0f };
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    list->Synchronize(scrollOptions);
    auto listLayout = list->GetLayout();
    listLayout.align = UI::UIAlign::Stretch;
    listLayout.flexShrink = 1.0f;
    list->SetLayout(listLayout);

    float contentHeight = LauncherDesign::kGapSmall;
    for (size_t index = 0; index < installs.size(); ++index)
    {
        const auto& install = installs[index];
        const float rowHeight = LauncherDesign::kInstallRowHeight;
        auto row = MakeFlexPanel("install-row-" + std::to_string(index), UI::UIStackDirection::Horizontal,
            width - 2.0f * LauncherDesign::kPagePadding, rowHeight, 0.0f, LauncherDesign::kGapMedium,
            { 12.0f, 8.0f }, index % 2u == 0u ? LauncherDesign::kColorMain : LauncherDesign::kColorControl);
        row->SetCornerRadius(5.0f);
        if (m_installsIcon.IsValid())
            row->AddChild(MakeHubImage("install-row-icon", m_installsIcon, 64u, 64u,
                28.0f, 28.0f, install.isValid ? LauncherDesign::kColorAccent : LauncherDesign::kColorWarning));
        else
            row->AddChild(MakeHubLabel("install-row-icon-fallback", "◇", 20u,
                LauncherDesign::kColorAccent, 28.0f, 30.0f));

        auto details = MakeFlexPanel("install-row-details", UI::UIStackDirection::Vertical,
            0.0f, 56.0f, 1.0f, 1.0f, {});
        const std::string version = install.versionLabel.empty()
            ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel;
        auto name = MakeHubLabel("install-row-version", std::string("Nullus Editor ") + version,
            15u, LauncherDesign::kColorText, 0.0f, 22.0f);
        name->SetTooltip(version);
        details->AddChild(std::move(name));
        auto path = MakeHubLabel("install-row-path", install.executablePath, 12u,
            LauncherDesign::kColorTextSecondary, 0.0f, 22.0f);
        path->SetTooltip(install.executablePath);
        details->AddChild(std::move(path));
        row->AddChild(std::move(details));
        row->AddChild(MakeHubLabel("install-row-status",
            Tr(install.isValid ? LauncherTextKey::ProjectValid : LauncherTextKey::InvalidInstalledVersion),
            12u, install.isValid ? LauncherDesign::kColorSuccess : LauncherDesign::kColorWarning, 144.0f, 34.0f));
        const std::string defaultText = install.isDefault
            ? std::string(Tr(LauncherTextKey::DefaultEditor)) : std::string{};
        row->AddChild(MakeHubLabel("install-row-default", defaultText, 12u,
            LauncherDesign::kColorAccent, 92.0f, 34.0f));
        row->AddChild(MakeHubButton("install-row-folder", Tr(LauncherTextKey::OpenInstallFolder), [this, path = install.executablePath]
        {
            OpenFolder(std::filesystem::path(path).parent_path());
        }, 92.0f, 32.0f, LauncherDesign::kColorControl));
        auto more = MakeHubButton("install-row-more", Tr(LauncherTextKey::MoreActions), [this, path = install.executablePath]
        {
            m_openInstallMenu = m_openInstallMenu == path ? std::string{} : path;
        }, 78.0f, 32.0f, LauncherDesign::kColorControl);
        more->SetTooltip(Tr(LauncherTextKey::MoreActions));
        row->AddChild(std::move(more));
        list->AddChild(std::move(row));
        contentHeight += rowHeight + LauncherDesign::kGapSmall;

        if (Platform::ArePathsEquivalent(m_openInstallMenu, install.executablePath))
        {
            auto menu = MakeFlexPanel("install-row-menu", UI::UIStackDirection::Horizontal,
                width - 2.0f * LauncherDesign::kPagePadding, 42.0f, 0.0f, LauncherDesign::kGapSmall,
                { 12.0f, 5.0f }, LauncherDesign::kColorControl);
            auto setDefault = MakeHubButton("install-set-default", Tr(LauncherTextKey::SetAsDefault), [this, path = install.executablePath]
            {
                if (m_settings.SetDefaultEngineExecutablePath(path) && m_settings.Save())
                {
                    RefreshInstallViews();
                    m_error.clear();
                    m_status = Tr(LauncherTextKey::DefaultEditor);
                }
            }, 128.0f, LauncherDesign::kControlHeight,
                install.isDefault ? LauncherDesign::kColorSelected : LauncherDesign::kColorMain);
            setDefault->SetEnabled(install.isValid && !install.isDefault);
            menu->AddChild(std::move(setDefault));
            if (!install.isValid)
            {
                menu->AddChild(MakeHubButton("install-relocate", Tr(LauncherTextKey::RelocateInstall), [this, path = install.executablePath]
                {
                    m_relocateInstallPath = path;
                    m_relocateInstallDialog = std::make_unique<Dialogs::OpenFileDialog>(
                        Tr(LauncherTextKey::RelocateInstall), path,
                        std::vector<std::string>{ "Executable", std::string(Platform::GetNativeExecutableFilePattern()) });
                }, 142.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorMain));
            }
            menu->AddChild(MakeHubButton("install-remove-record", Tr(LauncherTextKey::RemoveInstallRecord), [this, path = install.executablePath]
            {
                if (m_settings.RemoveEngineExecutablePath(path) && m_settings.Save())
                {
                    RefreshInstallViews();
                    m_openInstallMenu.clear();
                    m_error.clear();
                    m_status = Tr(LauncherTextKey::RemoveInstallRecord);
                }
                else
                {
                    m_error = Tr(LauncherTextKey::SaveFailed);
                }
            }, 156.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorMain));
            menu->AddChild(MakeHubLabel("install-remove-note", Tr(LauncherTextKey::InstallFilesRemain),
                11u, LauncherDesign::kColorTextSecondary, 0.0f, 28.0f, 1.0f));
            list->AddChild(std::move(menu));
            contentHeight += 48.0f;
        }
    }
    list->SetContentExtent({ width, contentHeight });
    page->AddChild(std::move(list));
    parent.AddChild(std::move(page));
}

void LauncherPanel::BuildFlexNewProjectPage(UI::UIElement& parent, const float width, const float height)
{
    EnsureTemplatesLoaded();
    auto page = MakeFlexPanel("new-project-page", UI::UIStackDirection::Vertical,
        width, height, 1.0f, 0.0f, {}, LauncherDesign::kColorMain);
    auto header = MakeFlexPanel("new-project-page-header", UI::UIStackDirection::Horizontal,
        width, LauncherDesign::kWizardHeaderHeight, 0.0f, LauncherDesign::kGapMedium,
        { LauncherDesign::kPagePadding, 8.0f }, LauncherDesign::kColorMain);
    auto headerLayout = header->GetLayout();
    headerLayout.align = UI::UIAlign::Center;
    header->SetLayout(headerLayout);
    header->AddChild(MakeHubIconTextButton("new-project-back", Tr(LauncherTextKey::ProjectsTitle), [this]
    {
        m_view = View::Projects;
        m_error.clear();
    }, m_actionIcons.back, 126.0f, 40.0f, LauncherDesign::kColorControl,
        Tr(LauncherTextKey::ProjectsTitle)));
    auto headerDivider = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "new-project-header-divider");
    headerDivider->SetBackgroundColor(LauncherDesign::kColorBorder);
    headerDivider->SetInteractive(false);
    headerDivider->SetLayout(FlexItemLayout(1.0f, 44.0f));
    header->AddChild(std::move(headerDivider));
    auto heading = MakeFlexPanel("new-project-page-heading", UI::UIStackDirection::Vertical,
        0.0f, 56.0f, 1.0f, 2.0f, {});
    heading->AddChild(MakeHubLabel("new-project-page-title", Tr(LauncherTextKey::NewProjectTitle),
        24u, LauncherDesign::kColorText, 0.0f, 30.0f));
    heading->AddChild(MakeHubLabel("new-project-page-subtitle", Tr(LauncherTextKey::SelectTemplate),
        14u, LauncherDesign::kColorTextSecondary, 0.0f, 22.0f));
    header->AddChild(std::move(heading));
    page->AddChild(std::move(header));

    const float bodyHeight = (std::max)(1.0f, height - LauncherDesign::kWizardHeaderHeight);
    const float columnGap = LauncherDesign::kGapLarge;
    const auto columns = LauncherDesign::CalculateWizardColumns(width);
    const float templateWidth = columns.templates;
    const float detailsWidth = columns.configuration;
    const float panelHeight = (std::max)(1.0f, bodyHeight - 2.0f * LauncherDesign::kWizardPanelPadding);
    auto body = MakeFlexPanel("new-project-body", UI::UIStackDirection::Horizontal,
        width, bodyHeight, 1.0f, columnGap,
        { LauncherDesign::kPagePadding, LauncherDesign::kWizardPanelPadding }, LauncherDesign::kColorMain);

    const auto& templates = m_templates.GetTemplates();
    const std::string allCategory(Tr(LauncherTextKey::AllTemplates));
    std::vector<std::string> categories{ allCategory };
    for (const auto& projectTemplate : templates)
    {
        if (std::find(categories.begin(), categories.end(), projectTemplate.category) == categories.end())
            categories.push_back(projectTemplate.category);
    }
    auto templateColumn = MakeFlexPanel("new-project-template-column", UI::UIStackDirection::Vertical,
        templateWidth, panelHeight, 0.0f, LauncherDesign::kGapMedium,
        { LauncherDesign::kWizardPanelPadding, LauncherDesign::kWizardPanelPadding }, LauncherDesign::kColorSidebar);
    templateColumn->SetCornerRadius(LauncherDesign::kWizardPanelCornerRadius);
    auto templatePanelStyle = templateColumn->GetStyle();
    templatePanelStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    templatePanelStyle.borderColor = LauncherDesign::kColorBorder;
    templateColumn->SetStyle(templatePanelStyle);
    const float templateInnerWidth = (std::max)(1.0f, templateWidth - 2.0f * LauncherDesign::kWizardPanelPadding);
    auto categoryBar = MakeFlexPanel("template-category-bar", UI::UIStackDirection::Horizontal,
        templateInnerWidth, 36.0f, 0.0f, LauncherDesign::kGapSmall, {});
    for (size_t categoryIndex = 0; categoryIndex < categories.size(); ++categoryIndex)
    {
        const auto category = categories[categoryIndex];
        const bool isAll = categoryIndex == 0u;
        const bool selected = isAll ? m_newCategory.empty() : m_newCategory == category;
        const float categoryWidth = isAll ? 162.0f : (std::min)(148.0f,
            (std::max)(112.0f, static_cast<float>(category.size()) * 9.0f + 24.0f));
        auto categoryButton = MakeHubButton("template-category-" + std::to_string(categoryIndex), category,
            [this, category, isAll]
            {
                m_newCategory = isAll ? std::string{} : category;
            }, categoryWidth, 36.0f, selected ? LauncherDesign::kColorSelected : LauncherDesign::kColorControl, selected);
        categoryButton->SetCornerRadius(6.0f);
        auto categoryStyle = categoryButton->GetStyle();
        if (selected)
        {
            categoryStyle.borderBottomWidth = 2.0f;
            categoryStyle.borderBottomWidthSpecified = true;
            categoryStyle.borderBottomColor = LauncherDesign::kColorAccent;
            categoryStyle.borderBottomColorSpecified = true;
        }
        categoryButton->SetStyle(categoryStyle);
        categoryBar->AddChild(std::move(categoryButton));
    }
    templateColumn->AddChild(std::move(categoryBar));
    auto searchGroup = MakeFlexPanel("template-search-group", UI::UIStackDirection::Horizontal,
        templateInnerWidth, 40.0f, 0.0f, LauncherDesign::kGapSmall,
        { 12.0f, 0.0f }, LauncherDesign::kColorControl);
    auto searchGroupLayout = searchGroup->GetLayout();
    searchGroupLayout.align = UI::UIAlign::Center;
    searchGroup->SetLayout(searchGroupLayout);
    searchGroup->SetCornerRadius(5.0f);
    auto searchGroupStyle = searchGroup->GetStyle();
    searchGroupStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    searchGroupStyle.borderColor = LauncherDesign::kColorBorder;
    searchGroup->SetStyle(searchGroupStyle);
    if (m_searchIcon.IsValid())
        searchGroup->AddChild(MakeHubImage("template-search-icon", m_searchIcon, 24u, 24u,
            18.0f, 18.0f, LauncherDesign::kColorTextSecondary));
    auto search = MakeHubField("template-search", m_templateSearch, Tr(LauncherTextKey::SearchTemplates),
        [this](const std::string_view value)
        {
            m_templateSearch.assign(value);
            m_error.clear();
        }, 0.0f, 1.0f);
    search->SetBackgroundColor({ 0.0f, 0.0f, 0.0f, 0.0f });
    search->SetCornerRadius(0.0f);
    search->SetTooltip(Tr(LauncherTextKey::SearchTemplates));
    searchGroup->AddChild(std::move(search));
    templateColumn->AddChild(std::move(searchGroup));

    const float templateListHeight = (std::max)(1.0f, panelHeight - 2.0f * LauncherDesign::kWizardPanelPadding - 36.0f -
        40.0f - 2.0f * LauncherDesign::kGapMedium);
    auto templateList = std::make_unique<UI::ScrollView>("template-list");
    UI::ScrollViewOptions templateScroll;
    templateScroll.region.size = { templateInnerWidth, templateListHeight };
    templateScroll.region.parentExtent = { templateInnerWidth, templateListHeight };
    templateScroll.region.fill = UI::UIScrollFill::Both;
    templateScroll.region.padding = { 0.0f, 2.0f };
    templateScroll.region.border = false;
    templateScroll.region.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
    templateList->Synchronize(templateScroll);
    auto templateListLayout = templateList->GetLayout();
    templateListLayout.flexShrink = 1.0f;
    templateListLayout.align = UI::UIAlign::Stretch;
    templateList->SetLayout(templateListLayout);

    const std::string searchText = LowerAscii(m_templateSearch);
    float templateContentHeight = 8.0f;
    size_t visibleTemplateCount = 0u;
    for (size_t index = 0u; index < templates.size(); ++index)
    {
        const auto& projectTemplate = templates[index];
        if (!m_newCategory.empty() && projectTemplate.category != m_newCategory)
            continue;
        if (!searchText.empty() && LowerAscii(projectTemplate.name).find(searchText) == std::string::npos &&
            LowerAscii(projectTemplate.description).find(searchText) == std::string::npos)
            continue;
        const bool selected = static_cast<int>(index) == m_newTemplateIndex;
        auto card = MakeHubButton("template-card-" + std::to_string(index), "", [this, index]
        {
            m_newTemplateIndex = static_cast<int>(index);
            m_error.clear();
        }, templateInnerWidth, 76.0f,
            selected ? LauncherDesign::kColorSelected : LauncherDesign::kColorControl, selected);
        card->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
            templateInnerWidth, 76.0f, 0.0f, LauncherDesign::kGapMedium,
            { 16.0f, 0.0f }, UI::UIAlign::Center, UI::UIJustify::Start));
        card->SetCornerRadius(7.0f);
        auto cardStyle = card->GetStyle();
        cardStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
        cardStyle.borderColor = selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorBorder;
        card->SetStyle(cardStyle);
        card->SetTooltip(projectTemplate.description);
        if (m_projectsIcon.IsValid())
            card->AddChild(MakeHubImage("template-card-icon", m_projectsIcon, 64u, 64u,
                44.0f, 44.0f, selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary));
        else
            card->AddChild(MakeHubLabel("template-card-icon-fallback", "◇", 22u,
                LauncherDesign::kColorAccent, 44.0f, 44.0f));
        auto cardText = MakeFlexPanel("template-card-text", UI::UIStackDirection::Vertical,
            0.0f, 54.0f, 1.0f, 3.0f, {});
        auto templateName = MakeHubLabel("template-card-name", projectTemplate.name, 15u,
            LauncherDesign::kColorText, 0.0f, 26.0f);
        templateName->SetInteractive(false);
        cardText->AddChild(std::move(templateName));
        auto templateCategory = MakeHubLabel("template-card-category", projectTemplate.category, 12u,
            LauncherDesign::kColorTextSecondary, 0.0f, 22.0f);
        templateCategory->SetInteractive(false);
        cardText->AddChild(std::move(templateCategory));
        card->AddChild(std::move(cardText));
        templateList->AddChild(std::move(card));
        templateContentHeight += 84.0f;
        ++visibleTemplateCount;
    }
    if (visibleTemplateCount == 0u)
    {
        templateList->AddChild(MakeHubLabel("template-list-empty", Tr(LauncherTextKey::NoMatchTemplate),
            14u, LauncherDesign::kColorTextSecondary, templateInnerWidth - 16.0f, 36.0f));
        templateContentHeight += 40.0f;
    }
    templateList->SetContentExtent({ templateInnerWidth, templateContentHeight });
    templateColumn->AddChild(std::move(templateList));
    body->AddChild(std::move(templateColumn));

    auto detail = MakeFlexPanel("new-project-details", UI::UIStackDirection::Vertical,
        detailsWidth, panelHeight, 1.0f, LauncherDesign::kGapSmall,
        { LauncherDesign::kWizardPanelPadding, LauncherDesign::kWizardPanelPadding }, LauncherDesign::kColorSidebar);
    detail->SetCornerRadius(LauncherDesign::kWizardPanelCornerRadius);
    auto detailStyle = detail->GetStyle();
    detailStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    detailStyle.borderColor = LauncherDesign::kColorBorder;
    detail->SetStyle(detailStyle);
    const float detailInnerWidth = (std::max)(1.0f, detailsWidth - 2.0f * LauncherDesign::kWizardPanelPadding);
    const float detailFooterHeight = LauncherDesign::kWizardFooterHeight;
    const float detailScrollHeight = (std::max)(1.0f, panelHeight - 2.0f * LauncherDesign::kWizardPanelPadding -
        detailFooterHeight - LauncherDesign::kGapSmall);
    const ProjectTemplate* selectedTemplate = GetSelectedTemplate();
    auto detailScroll = std::make_unique<UI::ScrollView>("new-project-detail-scroll");
    UI::ScrollViewOptions detailOptions;
    detailOptions.region.size = { detailInnerWidth, detailScrollHeight };
    detailOptions.region.parentExtent = detailOptions.region.size;
    detailOptions.region.fill = UI::UIScrollFill::Both;
    detailOptions.region.padding = { 0.0f, 2.0f };
    detailOptions.region.border = false;
    detailOptions.region.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
    detailScroll->Synchronize(detailOptions);
    auto detailLayout = detailScroll->GetLayout();
    detailLayout.flexShrink = 1.0f;
    detailLayout.align = UI::UIAlign::Stretch;
    detailScroll->SetLayout(detailLayout);

    float detailContentHeight = 0.0f;
    auto templateHeading = MakeFlexPanel("selected-template-heading", UI::UIStackDirection::Horizontal,
        detailInnerWidth, 64.0f, 0.0f, LauncherDesign::kGapMedium, {});
    if (m_projectsIcon.IsValid())
        templateHeading->AddChild(MakeHubImage("selected-template-icon", m_projectsIcon, 64u, 64u,
            52.0f, 52.0f, LauncherDesign::kColorAccent));
    else
        templateHeading->AddChild(MakeHubLabel("selected-template-icon-fallback", "◇", 24u,
            LauncherDesign::kColorAccent, 52.0f, 52.0f));
    auto selectedTemplateText = MakeFlexPanel("selected-template-copy", UI::UIStackDirection::Vertical,
        0.0f, 56.0f, 1.0f, 3.0f, {});
    selectedTemplateText->AddChild(MakeHubLabel("selected-template-name",
        selectedTemplate ? selectedTemplate->name : Tr(LauncherTextKey::SelectTemplate),
        19u, LauncherDesign::kColorText, 0.0f, 26.0f));
    selectedTemplateText->AddChild(MakeHubLabel("selected-template-category",
        selectedTemplate ? selectedTemplate->category : std::string{},
        14u, LauncherDesign::kColorTextSecondary, 0.0f, 22.0f));
    templateHeading->AddChild(std::move(selectedTemplateText));
    detailScroll->AddChild(std::move(templateHeading));
    detailContentHeight += 68.0f;
    if (selectedTemplate != nullptr)
    {
        auto description = MakeHubLabel("selected-template-description", selectedTemplate->description,
            14u, LauncherDesign::kColorTextSecondary, detailInnerWidth, 34.0f);
        description->SetTooltip(selectedTemplate->description);
        detailScroll->AddChild(std::move(description));
        detailContentHeight += 38.0f;
    }
    auto detailDivider = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "new-project-detail-divider");
    detailDivider->SetBackgroundColor(LauncherDesign::kColorBorder);
    detailDivider->SetInteractive(false);
    detailDivider->SetLayout(FlexItemLayout(detailInnerWidth, 1.0f));
    detailScroll->AddChild(std::move(detailDivider));
    detailContentHeight += 13.0f;

    const auto validInstalls = GetValidInstalls();
    auto editorIt = std::find_if(validInstalls.begin(), validInstalls.end(), [&](const LauncherInstallView& install)
    {
        return Platform::ArePathsEquivalent(install.executablePath, m_newEditorPath);
    });
    if (editorIt == validInstalls.end() && !validInstalls.empty())
        m_newEditorPath = validInstalls.front().executablePath;

    if (validInstalls.empty())
    {
        auto warning = MakeFlexPanel("new-project-no-editor-warning", UI::UIStackDirection::Horizontal,
            detailInnerWidth, 76.0f, 0.0f, LauncherDesign::kGapMedium,
            { 16.0f, 0.0f }, LauncherDesign::kColorWarningSurface);
        auto warningLayout = warning->GetLayout();
        warningLayout.align = UI::UIAlign::Center;
        warning->SetLayout(warningLayout);
        warning->SetCornerRadius(6.0f);
        auto warningStyle = warning->GetStyle();
        warningStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
        warningStyle.borderColor = LauncherDesign::kColorWarning;
        warning->SetStyle(warningStyle);
        if (m_actionIcons.statusWarning.IsValid())
            warning->AddChild(MakeHubImage("new-project-no-editor-icon", m_actionIcons.statusWarning,
                24u, 24u, 26.0f, 26.0f, LauncherDesign::kColorWarning));
        auto warningDivider = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "new-project-warning-divider");
        warningDivider->SetBackgroundColor(LauncherDesign::kColorWarning);
        warningDivider->SetInteractive(false);
        warningDivider->SetLayout(FlexItemLayout(1.0f, 42.0f));
        warning->AddChild(std::move(warningDivider));
        auto warningCopy = MakeFlexPanel("new-project-no-editor-copy", UI::UIStackDirection::Vertical,
            0.0f, 48.0f, 1.0f, 2.0f, {});
        warningCopy->AddChild(MakeHubLabel("new-project-no-editor-title", Tr(LauncherTextKey::WizardNoEditorVersionsTitle),
            15u, LauncherDesign::kColorWarning, 0.0f, 22.0f));
        warningCopy->AddChild(MakeHubLabel("new-project-no-editor-body", Tr(LauncherTextKey::WizardNoEditorVersionsBody),
            13u, LauncherDesign::kColorTextSecondary, 0.0f, 24.0f));
        warning->AddChild(std::move(warningCopy));
        auto goToInstalls = MakeHubButton("new-project-go-installs", Tr(LauncherTextKey::GoToInstalls), [this]
        {
            m_view = View::Installs;
            m_error.clear();
        }, 126.0f, 38.0f, LauncherDesign::kColorControl);
        auto goToInstallsStyle = goToInstalls->GetStyle();
        goToInstallsStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
        goToInstallsStyle.borderColor = LauncherDesign::kColorAccent;
        goToInstalls->SetStyle(goToInstallsStyle);
        warning->AddChild(std::move(goToInstalls));
        detailScroll->AddChild(std::move(warning));
        detailContentHeight += 86.0f;
    }

    const auto addFormLabel = [&](const char* id, const LauncherTextKey key)
    {
        detailScroll->AddChild(MakeHubLabel(id, Tr(key), 14u, LauncherDesign::kColorText,
            detailInnerWidth, 20.0f));
        detailContentHeight += 22.0f;
    };
    addFormLabel("new-project-name-label", LauncherTextKey::ProjectName);
    auto nameField = MakeHubField("new-project-name", m_newName, Tr(LauncherTextKey::ProjectName),
        [this](const std::string_view value)
        {
            m_newName.assign(value);
            m_newLocationDraft.clear();
            m_newLocationDraftActive = false;
            m_error.clear();
        }, detailInnerWidth, 0.0f);
    nameField->SetLayout(FlexItemLayout(detailInnerWidth, LauncherDesign::kWizardFormFieldHeight));
    nameField->SetEnabled(!m_creationInProgress);
    detailScroll->AddChild(std::move(nameField));
    detailContentHeight += LauncherDesign::kWizardFormFieldHeight + LauncherDesign::kGapSmall;

    addFormLabel("new-project-location-label", LauncherTextKey::Location);
    const std::string computedPath = (std::filesystem::path(m_newLocation) / m_newName).lexically_normal().string();
    const std::string finalPath = m_newLocationDraftActive ? m_newLocationDraft : computedPath;
    auto locationRow = MakeFlexPanel("new-project-location-row", UI::UIStackDirection::Horizontal,
        detailInnerWidth, LauncherDesign::kWizardFormFieldHeight, 0.0f, LauncherDesign::kGapSmall, {});
    auto locationField = MakeHubField("new-project-location", finalPath, Tr(LauncherTextKey::Location),
        [this](const std::string_view value)
        {
            const std::filesystem::path destination{ std::string(value) };
            m_newLocationDraft.assign(value);
            m_newLocationDraftActive = true;
            if (value.empty())
            {
                m_newLocation.clear();
            }
            else if (!destination.filename().empty() && !destination.parent_path().empty())
            {
                m_newName = destination.filename().string();
                m_newLocation = destination.parent_path().string();
            }
            m_error.clear();
        }, 0.0f, 1.0f);
    locationField->SetLayout(FlexItemLayout(0.0f, LauncherDesign::kWizardFormFieldHeight, 1.0f));
    locationField->SetEnabled(!m_creationInProgress);
    locationField->SetTooltip(finalPath);
    locationRow->AddChild(std::move(locationField));
    auto browse = MakeHubButton("new-project-browse", Tr(LauncherTextKey::Browse), [this]
    {
        m_locationDialog = std::make_unique<Dialogs::SelectFolderDialog>(
            Tr(LauncherTextKey::SelectLocation), m_newLocation);
    }, 96.0f, LauncherDesign::kWizardFormFieldHeight, LauncherDesign::kColorControl);
    browse->SetEnabled(!m_creationInProgress);
    locationRow->AddChild(std::move(browse));
    detailScroll->AddChild(std::move(locationRow));
    detailContentHeight += LauncherDesign::kWizardFormFieldHeight + LauncherDesign::kGapSmall;
    detailScroll->AddChild(MakeHubLabel("new-project-location-hint", Tr(LauncherTextKey::ProjectLocationHint),
        12u, LauncherDesign::kColorTextSecondary, detailInnerWidth, 20.0f));
    detailContentHeight += 24.0f;

    addFormLabel("new-project-editor-label", LauncherTextKey::EditorVersion);
    UI::DropdownOptions editorOptions;
    if (!validInstalls.empty())
    {
        for (const auto& install : validInstalls)
            editorOptions.items.push_back(install.versionLabel.empty()
                ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel);
        editorIt = std::find_if(validInstalls.begin(), validInstalls.end(), [&](const LauncherInstallView& install)
        {
            return Platform::ArePathsEquivalent(install.executablePath, m_newEditorPath);
        });
        editorOptions.selected = editorIt == validInstalls.end()
            ? 0 : static_cast<int32_t>(std::distance(validInstalls.begin(), editorIt));
    }
    else
    {
        editorOptions.items.emplace_back(Tr(LauncherTextKey::NoInstalledVersions));
        editorOptions.selected = 0;
    }
    auto editorDropdown = std::make_unique<UI::Dropdown>("new-project-editor-dropdown");
    (void)editorDropdown->Synchronize(editorOptions);
    editorDropdown->SetLayout(FlexItemLayout(detailInnerWidth, LauncherDesign::kWizardFormFieldHeight));
    editorDropdown->SetBackgroundColor(LauncherDesign::kColorControl);
    editorDropdown->SetCornerRadius(5.0f);
    auto editorStyle = editorDropdown->GetStyle();
    editorStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    editorStyle.borderColor = LauncherDesign::kColorBorder;
    editorDropdown->SetStyle(editorStyle);
    editorDropdown->SetEnabled(!m_creationInProgress && !validInstalls.empty());
    editorDropdown->SetTooltip(validInstalls.empty() ? Tr(LauncherTextKey::NoInstalledVersions) : m_newEditorPath);
    editorDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this, installs = validInstalls](UI::UIEvent& event)
    {
        if (const auto* control = dynamic_cast<const UI::Dropdown*>(event.target))
        {
            const int32_t selected = control->GetSelected();
            if (selected >= 0 && static_cast<size_t>(selected) < installs.size())
            {
                m_newEditorPath = installs[static_cast<size_t>(selected)].executablePath;
                m_error.clear();
            }
        }
    });
    detailScroll->AddChild(std::move(editorDropdown));
    detailContentHeight += LauncherDesign::kWizardFormFieldHeight + LauncherDesign::kGapSmall;
    if (validInstalls.empty())
    {
        detailScroll->AddChild(MakeHubLabel("new-project-editor-hint", Tr(LauncherTextKey::WizardNoEditorVersionsBody),
            12u, LauncherDesign::kColorTextSecondary, detailInnerWidth, 22.0f));
        detailContentHeight += 26.0f;
    }

    detailScroll->AddChild(MakeHubLabel("new-project-template-compatibility",
        selectedTemplate ? Tr(LauncherTextKey::TemplateEditorInfo) : Tr(LauncherTextKey::NoMatchTemplate),
        12u, LauncherDesign::kColorTextSecondary, detailInnerWidth, 22.0f));
    detailContentHeight += 28.0f;

    const ProjectCreationConfig config = BuildProjectCreationConfig();
    const auto validation = ProjectCreationService::Validate(config, selectedTemplate);
    std::string validationText;
    Maths::Color validationColor = LauncherDesign::kColorWarning;
    if (!m_error.empty())
    {
        validationText = m_error;
        validationColor = LauncherDesign::kColorError;
    }
    else if (m_creationInProgress)
    {
        validationText = Tr(LauncherTextKey::CreatingProject);
        validationColor = LauncherDesign::kColorAccent;
    }
    else if (!validInstalls.empty() && !validation.ok)
    {
        validationText = Tr(validation.messageKey);
        if (validation.messageKey == LauncherTextKey::DirExistsPrefix)
            validationText += " " + finalPath;
    }
    if (!validationText.empty())
    {
        auto validationMessage = MakeHubLabel("new-project-validation", std::move(validationText),
            12u, validationColor, detailInnerWidth, 28.0f);
        validationMessage->SetTooltip(m_error);
        detailScroll->AddChild(std::move(validationMessage));
        detailContentHeight += 32.0f;
    }

    auto advanced = MakeHubButton("new-project-advanced-toggle", {}, [this]
        {
            m_newAdvanced = !m_newAdvanced;
        }, detailInnerWidth, 44.0f, LauncherDesign::kColorControl, m_newAdvanced);
    advanced->SetLayout(FlexContainerLayout(UI::UIStackDirection::Horizontal,
        detailInnerWidth, 44.0f, 0.0f, LauncherDesign::kGapSmall,
        { 14.0f, 0.0f }, UI::UIAlign::Center, UI::UIJustify::Start));
    advanced->SetCornerRadius(5.0f);
    auto advancedChevron = std::make_unique<UI::DisclosureArrow>("new-project-advanced-chevron",
        m_newAdvanced ? UI::DisclosureArrowDirection::Up : UI::DisclosureArrowDirection::Down);
    advancedChevron->SetLayout(FlexItemLayout(18.0f, 24.0f));
    advancedChevron->SetArrowColor(LauncherDesign::kColorTextSecondary);
    advanced->AddChild(std::move(advancedChevron));
    advanced->AddChild(MakeHubLabel("new-project-advanced-label", Tr(LauncherTextKey::Advanced),
        15u, LauncherDesign::kColorText, 0.0f, 24.0f, 1.0f));
    auto advancedStyle = advanced->GetStyle();
    advancedStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    advancedStyle.borderColor = LauncherDesign::kColorBorder;
    advanced->SetStyle(advancedStyle);
    advanced->SetEnabled(!m_creationInProgress);
    detailScroll->AddChild(std::move(advanced));
    detailContentHeight += LauncherDesign::kControlHeight + LauncherDesign::kGapSmall;
    if (m_newAdvanced)
    {
        addFormLabel("new-project-resolution-label", LauncherTextKey::Resolution);
        auto resolutionRow = MakeFlexPanel("new-project-resolution-row", UI::UIStackDirection::Horizontal,
            detailInnerWidth, LauncherDesign::kControlHeight, 0.0f, LauncherDesign::kGapSmall, {});
        auto widthField = MakeHubField("new-project-width", m_newWidthText, "Width",
            [this](const std::string_view value) { m_newWidthText.assign(value); }, 0.0f, 1.0f);
        auto heightField = MakeHubField("new-project-height", m_newHeightText, "Height",
            [this](const std::string_view value) { m_newHeightText.assign(value); }, 0.0f, 1.0f);
        widthField->SetEnabled(!m_creationInProgress);
        heightField->SetEnabled(!m_creationInProgress);
        resolutionRow->AddChild(std::move(widthField));
        resolutionRow->AddChild(std::move(heightField));
        detailScroll->AddChild(std::move(resolutionRow));
        detailContentHeight += LauncherDesign::kControlHeight + LauncherDesign::kGapSmall;

        const auto& backends = LauncherBackendChoices();
        const std::string backendLabel = backends.empty() ? std::string(Tr(LauncherTextKey::CommonNone)) :
            Render::ToString(backends[static_cast<size_t>((std::max)(0, m_newBackendIndex)) % backends.size()]);
        auto backendButton = MakeHubButton("new-project-backend",
            std::string(Tr(LauncherTextKey::BackendLabel)) + ": " + backendLabel,
            [this, count = backends.size()]
            {
                if (count > 0u)
                    m_newBackendIndex = (m_newBackendIndex + 1) % static_cast<int>(count);
        }, detailInnerWidth, LauncherDesign::kControlHeight, LauncherDesign::kColorControl);
        backendButton->SetEnabled(!m_creationInProgress && !backends.empty());
        detailScroll->AddChild(std::move(backendButton));
        auto vsync = MakeHubButton("new-project-vsync",
            std::string(Tr(LauncherTextKey::VerticalSynchronization)) + ": " + OnOff(m_newVsync), [this]
            {
                m_newVsync = !m_newVsync;
            }, detailInnerWidth, LauncherDesign::kControlHeight, LauncherDesign::kColorControl, m_newVsync);
        vsync->SetEnabled(!m_creationInProgress);
        detailScroll->AddChild(std::move(vsync));
        auto multisampling = MakeHubButton("new-project-multisampling",
            std::string(Tr(LauncherTextKey::Multisampling)) + ": " + OnOff(m_newMultisampling), [this]
            {
                m_newMultisampling = !m_newMultisampling;
            }, detailInnerWidth, LauncherDesign::kControlHeight, LauncherDesign::kColorControl, m_newMultisampling);
        multisampling->SetEnabled(!m_creationInProgress);
        detailScroll->AddChild(std::move(multisampling));
        detailContentHeight += 3.0f * (LauncherDesign::kControlHeight + LauncherDesign::kGapSmall);
    }

    detailScroll->SetContentExtent({ detailInnerWidth, detailContentHeight + LauncherDesign::kGapLarge });
    detail->AddChild(std::move(detailScroll));
    auto footerActions = MakeFlexPanel("new-project-footer-actions", UI::UIStackDirection::Horizontal,
        detailInnerWidth, detailFooterHeight, 0.0f, LauncherDesign::kGapSmall,
        {}, { 0.0f, 0.0f, 0.0f, 0.0f }, UI::UIJustify::End);
    auto footerLayout = footerActions->GetLayout();
    footerLayout.align = UI::UIAlign::Center;
    footerActions->SetLayout(footerLayout);
    auto cancel = MakeHubButton("new-project-cancel", Tr(LauncherTextKey::Cancel), [this]
    {
        m_view = View::Projects;
        m_error.clear();
    }, 128.0f, 42.0f, LauncherDesign::kColorControl);
    cancel->SetEnabled(!m_creationInProgress);
    auto cancelStyle = cancel->GetStyle();
    cancelStyle.borderWidth = LauncherDesign::kWizardPanelBorderWidth;
    cancelStyle.borderColor = LauncherDesign::kColorBorder;
    cancel->SetStyle(cancelStyle);
    footerActions->AddChild(std::move(cancel));
    auto create = MakeHubButton("new-project-create",
        m_creationInProgress ? std::string(Tr(LauncherTextKey::CreatingProject)) : std::string(Tr(LauncherTextKey::CreateProject)),
        [this]
        {
            CreateProject();
        }, 184.0f, 42.0f, LauncherDesign::kColorAccent);
    create->SetEnabled(validation.ok && !m_creationInProgress);
    footerActions->AddChild(std::move(create));
    detail->AddChild(std::move(footerActions));
    body->AddChild(std::move(detail));
    page->AddChild(std::move(body));
    parent.AddChild(std::move(page));
}

void LauncherPanel::BuildFlexSettingsPage(UI::UIElement& parent, const float width, const float height)
{
    auto page = MakeFlexPanel("settings-page", UI::UIStackDirection::Vertical,
        width, height, 1.0f, 0.0f, {}, LauncherDesign::kColorMain);
    auto header = MakeFlexPanel("settings-page-header", UI::UIStackDirection::Vertical,
        width, LauncherDesign::kPageHeaderHeight, 0.0f, 3.0f,
        { LauncherDesign::kPagePadding, 10.0f }, LauncherDesign::kColorMain);
    header->AddChild(MakeHubLabel("settings-page-title", Tr(LauncherTextKey::Settings),
        24u, LauncherDesign::kColorText, 0.0f, 30.0f));
    header->AddChild(MakeHubLabel("settings-page-subtitle", Tr(LauncherTextKey::SettingsSubtitle),
        14u, LauncherDesign::kColorTextSecondary, 0.0f, 22.0f));
    page->AddChild(std::move(header));

    const auto validInstalls = GetValidInstalls();
    const float contentHeight = (std::max)(1.0f, height - LauncherDesign::kPageHeaderHeight);
    auto content = MakeFlexPanel("settings-content", UI::UIStackDirection::Vertical,
        width, contentHeight, 1.0f, LauncherDesign::kGapMedium,
        { LauncherDesign::kPagePadding, LauncherDesign::kGapMedium }, LauncherDesign::kColorMain);

    auto defaultEditor = MakeFlexPanel("settings-default-editor", UI::UIStackDirection::Vertical,
        width - 2.0f * LauncherDesign::kPagePadding, 126.0f, 0.0f, LauncherDesign::kGapSmall,
        { 16.0f, 12.0f }, LauncherDesign::kColorSidebar);
    defaultEditor->SetCornerRadius(5.0f);
    defaultEditor->AddChild(MakeHubLabel("settings-default-editor-title", Tr(LauncherTextKey::DefaultEditor),
        16u, LauncherDesign::kColorText, 0.0f, 24.0f));
    if (validInstalls.empty())
    {
        auto row = MakeFlexPanel("settings-default-editor-empty", UI::UIStackDirection::Horizontal,
            0.0f, LauncherDesign::kControlHeight, 0.0f, LauncherDesign::kGapSmall, {});
        row->AddChild(MakeHubLabel("settings-no-editor", Tr(LauncherTextKey::NoInstalledVersions),
            13u, LauncherDesign::kColorWarning, 0.0f, LauncherDesign::kControlHeight, 1.0f));
        row->AddChild(MakeHubButton("settings-go-installs", Tr(LauncherTextKey::GoToInstalls), [this]
        {
            m_view = View::Installs;
        }, 142.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorControl));
        defaultEditor->AddChild(std::move(row));
    }
    else
    {
        UI::DropdownOptions editorOptions;
        int32_t selectedIndex = -1;
        for (size_t index = 0; index < validInstalls.size(); ++index)
        {
            const auto& install = validInstalls[index];
            editorOptions.items.push_back(install.versionLabel.empty()
                ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel);
            if (install.isDefault)
                selectedIndex = static_cast<int32_t>(index);
        }
        if (selectedIndex < 0)
            selectedIndex = 0;
        editorOptions.selected = selectedIndex;
        auto dropdown = std::make_unique<UI::Dropdown>("settings-default-editor-dropdown");
        (void)dropdown->Synchronize(editorOptions);
        dropdown->SetLayout(FlexItemLayout((std::min)(560.0f, width - 2.0f * LauncherDesign::kPagePadding - 32.0f),
            LauncherDesign::kControlHeight));
        dropdown->SetBackgroundColor(LauncherDesign::kColorControl);
        dropdown->SetCornerRadius(4.0f);
        dropdown->AddEventListener(UI::UIEventType::ValueChanged, [this, validInstalls](UI::UIEvent& event)
        {
            if (const auto* control = dynamic_cast<const UI::Dropdown*>(event.target))
            {
                const int32_t selected = control->GetSelected();
                if (selected >= 0 && static_cast<size_t>(selected) < validInstalls.size())
                {
                    const auto& executable = validInstalls[static_cast<size_t>(selected)].executablePath;
                    if (!m_settings.SetDefaultEngineExecutablePath(executable) || !m_settings.Save())
                    {
                        m_error = Tr(LauncherTextKey::SaveFailed);
                        return;
                    }
                    RefreshInstallViews();
                    m_status = Tr(LauncherTextKey::DefaultEditor);
                    m_error.clear();
                }
            }
        });
        dropdown->SetTooltip(validInstalls[static_cast<size_t>(selectedIndex)].executablePath);
        defaultEditor->AddChild(std::move(dropdown));
    }
    content->AddChild(std::move(defaultEditor));

    std::error_code pathError;
    auto dataPath = std::filesystem::absolute(m_settings.GetFilePath(), pathError).parent_path();
    if (pathError)
        dataPath = std::filesystem::current_path(pathError);
    auto dataLocation = MakeFlexPanel("settings-data-location", UI::UIStackDirection::Vertical,
        width - 2.0f * LauncherDesign::kPagePadding, 122.0f, 0.0f, LauncherDesign::kGapSmall,
        { 16.0f, 12.0f }, LauncherDesign::kColorSidebar);
    dataLocation->SetCornerRadius(5.0f);
    dataLocation->AddChild(MakeHubLabel("settings-data-title", Tr(LauncherTextKey::SettingsDataLocation),
        16u, LauncherDesign::kColorText, 0.0f, 24.0f));
    auto dataPathLabel = MakeHubLabel("settings-data-path", dataPath.string(), 12u,
        LauncherDesign::kColorTextSecondary, width - 2.0f * LauncherDesign::kPagePadding - 32.0f, 24.0f);
    dataPathLabel->SetTooltip(dataPath.string());
    dataLocation->AddChild(std::move(dataPathLabel));
    dataLocation->AddChild(MakeHubButton("settings-open-data", Tr(LauncherTextKey::OpenDataFolder), [this, dataPath]
    {
        OpenFolder(dataPath);
    }, 152.0f, LauncherDesign::kControlHeight, LauncherDesign::kColorControl));
    content->AddChild(std::move(dataLocation));

    auto hubVersion = MakeFlexPanel("settings-hub-version", UI::UIStackDirection::Vertical,
        width - 2.0f * LauncherDesign::kPagePadding, 80.0f, 0.0f, LauncherDesign::kGapSmall,
        { 16.0f, 12.0f }, LauncherDesign::kColorSidebar);
    hubVersion->SetCornerRadius(5.0f);
    hubVersion->AddChild(MakeHubLabel("settings-hub-version-title", Tr(LauncherTextKey::SettingsHubVersion),
        16u, LauncherDesign::kColorText, 0.0f, 24.0f));
#ifdef NLS_ENGINE_VERSION_STRING
    const std::string versionText = std::string("Nullus Hub ") + NLS_ENGINE_VERSION_STRING;
#else
    const std::string versionText = "Nullus Hub";
#endif
    hubVersion->AddChild(MakeHubLabel("settings-hub-version-value", versionText, 13u,
        LauncherDesign::kColorTextSecondary, 0.0f, 22.0f));
    content->AddChild(std::move(hubVersion));
    page->AddChild(std::move(content));
    parent.AddChild(std::move(page));
}

void LauncherPanel::BuildProjectsPageDocument(UI::UIElement& parent, const float width, const float height)
{
    auto document = LoadLauncherPage("Projects");
    if (document.root == nullptr)
        return;
    auto& page = *document.root;
    SetUiClass(&page, "is-compact", width < LauncherDesign::kCompactPageBreakpoint);
    UI::UIDataContext pageContext;
    UI::UIBindingEngine pageBindings;
    page.AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
    {
        if (m_openProjectMenu.empty())
            return;

        for (auto* target = event.target; target != nullptr; target = target->GetParent())
        {
            const auto& name = target->GetName();
            if (name == "contextMenu" || name == "project-row-more" || name == "project-card-more")
                return;
        }
        m_openProjectMenu.clear();
    }, true);

    BindNxmlText(page, pageContext, pageBindings, "projects-page-title", Tr(LauncherTextKey::ProjectsTitle));
    BindNxmlText(page, pageContext, pageBindings, "projects-page-subtitle", Tr(LauncherTextKey::ProjectsSubtitle));
    BindNxmlText(page, pageContext, pageBindings, "projects-open-label",
        std::string(Tr(LauncherTextKey::OpenProject)) + "...");
    BindNxmlText(page, pageContext, pageBindings, "projects-new-label", Tr(LauncherTextKey::NewProject));
    BindHubImage(page, "projects-open-icon", m_actionIcons.openFolder, 24u, 24u);
    BindHubImage(page, "projects-new-icon", m_actionIcons.add, 24u, 24u);
    BindHubClick(page, "projects-open-existing", [this] { AddExistingProject(); });
    BindHubClick(page, "projects-new", [this]
    {
        m_view = View::NewProject;
        m_error.clear();
    });

    const auto& recentProjects = m_settings.GetHubPreferences().recentProjects;
    const size_t recentCount = recentProjects.empty() ? m_projects.size() : recentProjects.size();
    BindNxmlText(page, pageContext, pageBindings, "projects-filter-recent-label", Tr(LauncherTextKey::RecentProjects));
    BindNxmlText(page, pageContext, pageBindings, "projects-filter-recent-count", std::to_string(recentCount));
    BindNxmlText(page, pageContext, pageBindings, "projects-filter-all-label", Tr(LauncherTextKey::AllProjects));
    BindNxmlText(page, pageContext, pageBindings, "projects-filter-starred-label", Tr(LauncherTextKey::StarredProjects));
    BindHubImage(page, "projects-filter-starred-icon", m_actionIcons.starOutline, 24u, 24u);

    const auto bindFilter = [&](const char* buttonName, const ProjectFilter filter)
    {
        auto* button = page.FindByName(buttonName);
        SetUiClass(button, "selected", m_projectFilter == filter);
        BindHubClick(page, buttonName, [this, filter]
        {
            m_projectFilter = filter;
            m_error.clear();
        });
    };
    bindFilter("projects-filter-recent", ProjectFilter::Recent);
    bindFilter("projects-filter-all", ProjectFilter::All);
    bindFilter("projects-filter-starred", ProjectFilter::Starred);

    if (auto* search = page.FindByName("projects-search"))
        BindHubTextField(page, "projects-search", m_search, Tr(LauncherTextKey::ProjectsSearchHint),
            [this](const std::string_view value) { m_search.assign(value); });
    BindHubImage(page, "projects-search-icon", m_searchIcon, 24u, 24u, LauncherDesign::kColorTextSecondary);

    const auto bindSort = [&](const char* buttonName, const char* indicatorName, const SortColumn column,
        const bool ascending)
    {
        auto* indicator = page.FindByName(indicatorName);
        const bool active = m_sort == column;
        SetUiClass(indicator, "is-active", active);
        if (indicator != nullptr)
            indicator->SetVisible(active);
        BindNxmlText(page, pageContext, pageBindings, indicatorName,
            active ? (m_sortAscending ? "▲" : "▼") : "");
        BindHubClick(page, buttonName, [this, column] { ToggleSort(column); });
        (void)ascending;
    };
    BindNxmlText(page, pageContext, pageBindings, "projects-col-name-label", Tr(LauncherTextKey::Name));
    BindNxmlText(page, pageContext, pageBindings, "projects-col-editor-label", Tr(LauncherTextKey::EditorVersion));
    BindNxmlText(page, pageContext, pageBindings, "projects-col-modified-label", Tr(LauncherTextKey::Modified));
    BindNxmlText(page, pageContext, pageBindings, "projects-col-path-label", Tr(LauncherTextKey::ProjectPath));
    bindSort("projects-col-name", "projects-col-name-sort", SortColumn::Name, true);
    bindSort("projects-col-editor", "projects-col-editor-sort", SortColumn::EditorVersion, false);
    bindSort("projects-col-modified", "projects-col-modified-sort", SortColumn::Modified, false);

    auto* listView = dynamic_cast<UI::GridViewControl*>(page.FindByName("projects-table"));
    auto* gridView = dynamic_cast<UI::ScrollView*>(page.FindByName("projects-grid"));
    auto* listHeader = page.FindByName("projects-list-header");
    auto* items = page.FindByName("projects-items");
    if (listView == nullptr || gridView == nullptr || items == nullptr)
        return;
    SetUiClass(page.FindByName("projects-list-view"), "selected", !m_showProjectGrid);
    SetUiClass(page.FindByName("projects-grid-view"), "selected", m_showProjectGrid);
    SetUiClass(&page, "is-grid", m_showProjectGrid);
    BindHubImage(page, "projects-list-view-icon", m_actionIcons.listView, 24u, 24u,
        LauncherDesign::kColorTextSecondary);
    BindHubImage(page, "projects-grid-view-icon", m_actionIcons.gridView, 24u, 24u,
        LauncherDesign::kColorTextSecondary);
    BindHubClick(page, "projects-list-view", [this] { m_showProjectGrid = false; m_openProjectMenu.clear(); });
    BindHubClick(page, "projects-grid-view", [this] { m_showProjectGrid = true; m_openProjectMenu.clear(); });
    SetUiClass(items, "is-grid", m_showProjectGrid);

    const auto visibleProjects = SortedProjects();
    m_projectTableModel.SetPaths(visibleProjects);
    const bool anyProjects = !m_projects.empty();
    const bool empty = visibleProjects.empty();
    SetUiClass(&page, "is-empty", empty);
    SetUiClass(listView, "hidden", empty || m_showProjectGrid);
    SetUiClass(gridView, "hidden", empty || !m_showProjectGrid);
    SetUiClass(page.FindByName("projects-empty-state"), "hidden", !empty);
    SetUiClass(page.FindByName("projects-empty-actions"), "hidden", anyProjects);
    BindNxmlText(page, pageContext, pageBindings, "projects-empty-title",
        anyProjects ? Tr(LauncherTextKey::NoMatchTemplate) : Tr(LauncherTextKey::NoProjects));
    BindNxmlText(page, pageContext, pageBindings, "projects-empty-description",
        Tr(LauncherTextKey::EmptyStateDescription));
    BindNxmlText(page, pageContext, pageBindings, "projects-empty-open-label",
        Tr(LauncherTextKey::OpenExistingProject));
    BindNxmlText(page, pageContext, pageBindings, "projects-empty-new-label", Tr(LauncherTextKey::NewProject));
    BindHubClick(page, "projects-empty-open", [this] { AddExistingProject(); });
    BindHubClick(page, "projects-empty-new", [this]
    {
        m_view = View::NewProject;
        m_error.clear();
    });

    UI::TableSettings tableSettings;
    // The GridViewControl's row builder sizes each row from TableSettings rather than
    // the styled viewport rect. Account for the page gutters here so its rows keep
    // the same right inset as the authored left margin on the list.
    tableSettings.width = (std::max)(0.0f, width - 2.0f * LauncherDesign::kPagePadding);
    tableSettings.height = (std::max)(0.0f, height - 200.0f);
    tableSettings.rowHeight = LauncherDesign::kProjectRowHeight;
    tableSettings.rowSpacing = LauncherDesign::kGapSmall;
    tableSettings.headerMode = UI::ETableHeaderMode::None;
    tableSettings.allowRowSelection = false;
    tableSettings.overscanRows = 3u;
    UI::TableColumn projectColumn;
    projectColumn.id = "project";
    projectColumn.widthMode = UI::ETableColumnWidth::Stretch;
    listView->SetColumns({ std::move(projectColumn) });
    listView->SetRowBuilder([this](const UI::TableRow&, const uint32_t modelIndex)
    {
        const auto path = m_projectTableModel.GetPath(modelIndex);
        return path.empty() ? std::unique_ptr<UI::UIElement>{} :
            BuildProjectItem(std::string(path), modelIndex, false);
    });
    listView->SetSettings(tableSettings);
    listView->SetModel(&m_projectTableModel);
    listView->SetScrollChangedCallback([this](const float offset) { m_projectTableScrollOffset = offset; });
    listView->SetAutoSizeToLayout(true);
    listView->SetScrollOffset(m_projectTableScrollOffset);

    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.padding = { 0.0f, 0.0f };
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    gridView->SynchronizeToLayout(scrollOptions);

    constexpr float gridGap = LauncherDesign::kGapMedium;
    constexpr float gridMinimumCardWidth = 300.0f;
    constexpr float gridCardHeight = 140.0f;
    constexpr float gridHorizontalPadding = 2.0f * LauncherDesign::kPagePadding;
    const float gridContentWidth = (std::max)(1.0f, width - gridHorizontalPadding);
    const size_t gridColumnCount = (std::max)(size_t{ 1u }, static_cast<size_t>(
        (gridContentWidth + gridGap) / (gridMinimumCardWidth + gridGap)));
    const float gridCardWidth = (gridContentWidth - gridGap * static_cast<float>(gridColumnCount - 1u)) /
        static_cast<float>(gridColumnCount);
    const size_t gridRowCount = (visibleProjects.size() + gridColumnCount - 1u) / gridColumnCount;
    float contentHeight = 16.0f;
    if (gridRowCount > 0u)
        contentHeight += static_cast<float>(gridRowCount) * gridCardHeight +
            static_cast<float>(gridRowCount - 1u) * gridGap;
    for (size_t index = 0u; m_showProjectGrid && index < visibleProjects.size(); ++index)
    {
        const auto& project = visibleProjects[index];
        auto card = BuildProjectItem(project, index, true);
        if (card == nullptr)
            continue;
        auto cardLayout = card->GetLayout();
        cardLayout.size = { gridCardWidth, gridCardHeight };
        cardLayout.flexGrow = 0.0f;
        cardLayout.flexShrink = 0.0f;
        card->SetLayout(cardLayout);
        items->AddChild(std::move(card));
    }
    auto itemsLayout = items->GetLayout();
    itemsLayout.size = { width, contentHeight };
    items->SetLayout(itemsLayout);
    gridView->SetContentExtent({ width, contentHeight });

    if (!m_openProjectMenu.empty())
    {
        const std::string project = m_openProjectMenu;
        const bool valid = ProjectRegistry::Inspect(project).state == ProjectRecordState::Valid;
        const auto validInstalls = GetValidInstalls();
        std::vector<UI::ContextMenuEntrySpec> entries;
        std::vector<std::function<void()>> actions;
        const auto addMenuEntry = [&](std::string label, std::function<void()> action,
            const bool enabled = true, const bool checkable = false, const bool checked = false)
        {
            UI::ContextMenuEntrySpec entry;
            entry.label = std::move(label);
            entry.enabled = enabled;
            entry.checkable = checkable;
            entry.checked = checked;
            entries.push_back(std::move(entry));
            actions.push_back(std::move(action));
        };
        const auto addSeparator = [&]
        {
            UI::ContextMenuEntrySpec entry;
            entry.separator = true;
            entries.push_back(std::move(entry));
            actions.emplace_back();
        };
        addMenuEntry(Tr(LauncherTextKey::OpenProject), [this, project] { OpenProject(project); }, valid && !validInstalls.empty());
        addSeparator();
        std::error_code projectDirectoryError;
        const bool projectDirectoryExists = std::filesystem::is_directory(project, projectDirectoryError) && !projectDirectoryError;
        addMenuEntry(Tr(LauncherTextKey::OpenFolder), [this, project] { OpenFolder(project); }, projectDirectoryExists);
        addMenuEntry(Tr(LauncherTextKey::CopyPath), [this, project]
        {
            if (m_window != nullptr && m_window->SetClipboardText(project))
                m_status = Tr(LauncherTextKey::CopyPath);
        });
        if (!valid)
            addMenuEntry(Tr(LauncherTextKey::LocateProject), [this, project]
            {
                m_relocateProjectPath = project;
                m_relocateProjectDialog = std::make_unique<Dialogs::OpenFileDialog>(
                    Tr(LauncherTextKey::LocateProject), project,
                    std::vector<std::string>{ "Nullus project", "*.nullus" });
            });
        addMenuEntry(Tr(LauncherTextKey::RemoveProjectFromHub), [this, project] { RemoveProjectRecord(project); });
        addSeparator();
        addMenuEntry(Tr(LauncherTextKey::ChooseEditorVersion), {}, false);
        if (validInstalls.empty())
            addMenuEntry(Tr(LauncherTextKey::GoToInstalls), [this] { m_view = View::Installs; });
        else
        {
            const auto currentEditor = ReadProjectLastEditorExecutable(project);
            for (const auto& install : validInstalls)
            {
                const std::string version = install.versionLabel.empty()
                    ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel;
                const bool selectedEditor = Platform::ArePathsEquivalent(currentEditor, install.executablePath);
                addMenuEntry(version, [this, project, executable = install.executablePath]
                {
                    AssignProjectEditor(project, executable);
                }, true, true, selectedEditor);
            }
        }

        UI::PanelTreeSizes menuSizes;
        menuSizes.surfaceWidth = width;
        menuSizes.surfaceHeight = height;
        menuSizes.inset = 8.0f;
        menuSizes.labelHeight = 36.0f;
        std::vector<size_t> drawnEntries;
        auto overlay = UI::BuildContextMenuTree(menuSizes, m_projectMenuAnchor.x, m_projectMenuAnchor.y,
            entries, {}, &drawnEntries);
        if (overlay != nullptr)
        {
            // This full-page layer is only a layout host. Its menu child remains hit-testable, while clicks outside the
            // menu must reach the Launcher controls underneath so search, view switching, and row actions keep working.
            // The page capture listener dismisses the menu before the underlying control handles that same click.
            overlay->SetInteractive(false);
            const auto& overlayChildren = overlay->GetChildren();
            if (!overlayChildren.empty() && overlayChildren.front() != nullptr)
            {
                const auto& menuRows = overlayChildren.front()->GetChildren();
                const size_t rowCount = std::min(menuRows.size(), drawnEntries.size());
                for (size_t rowIndex = 0u; rowIndex < rowCount; ++rowIndex)
                {
                    const size_t entryIndex = drawnEntries[rowIndex];
                    if (menuRows[rowIndex] == nullptr || entryIndex >= entries.size() ||
                        entryIndex >= actions.size() || entries[entryIndex].separator || !actions[entryIndex])
                        continue;
                    auto action = actions[entryIndex];
                    menuRows[rowIndex]->AddEventListener(UI::UIEventType::Click,
                        [this, action = std::move(action)](UI::UIEvent& event) mutable
                        {
                            event.StopPropagation();
                            m_openProjectMenu.clear();
                            action();
                        });
                }
            }
            page.AddChild(std::move(overlay));
        }
    }

    document.ApplyStyles();
    const auto setDisplay = [](UI::UIElement* element, const bool visible)
    {
        if (element == nullptr)
            return;
        auto layout = element->GetLayout();
        layout.display = visible ? UI::UIDisplay::Flex : UI::UIDisplay::None;
        element->SetLayout(layout);
    };
    setDisplay(listView, !empty && !m_showProjectGrid);
    setDisplay(gridView, !empty && m_showProjectGrid);
    setDisplay(listHeader, !m_showProjectGrid);
    setDisplay(page.FindByName("projects-empty-state"), empty);
    setDisplay(page.FindByName("projects-empty-actions"), empty && !anyProjects);
    parent.AddChild(std::move(document.root));
}

void LauncherPanel::BuildInstallsPageDocument(UI::UIElement& parent, const float width, const float height)
{
    auto document = LoadLauncherPage("Installs");
    if (document.root == nullptr)
        return;
    auto& page = *document.root;
    SetUiClass(&page, "is-compact", width < LauncherDesign::kCompactPageBreakpoint);
    const auto addVersion = [this]
    {
        m_engineDialog = std::make_unique<Dialogs::OpenFileDialog>(Tr(LauncherTextKey::SelectEngineExecutable),
            "", std::vector<std::string>{ "Executable", std::string(Platform::GetNativeExecutableFilePattern()) });
    };
    BindHubText(page, "installs-page-title", Tr(LauncherTextKey::Installs));
    BindHubText(page, "installs-page-subtitle", Tr(LauncherTextKey::InstallsSubtitle));
    BindHubText(page, "installs-add-label", Tr(LauncherTextKey::AddVersion));
    BindHubImage(page, "installs-add-icon", m_actionIcons.add, 24u, 24u);
    BindHubClick(page, "installs-add-version", addVersion);
    BindHubText(page, "installs-empty-title", Tr(LauncherTextKey::NoInstalledVersions));
    BindHubText(page, "installs-empty-description", Tr(LauncherTextKey::EngineExecutableHint));
    BindHubText(page, "installs-empty-add-label", Tr(LauncherTextKey::AddVersion));
    BindHubImage(page, "installs-empty-icon", m_installsIcon, 64u, 64u, LauncherDesign::kColorTextSecondary);
    BindHubClick(page, "installs-empty-add", addVersion);
    BindHubText(page, "installs-col-version", Tr(LauncherTextKey::EditorVersion));
    BindHubText(page, "installs-col-status", Tr(LauncherTextKey::Status));
    BindHubText(page, "installs-col-default", Tr(LauncherTextKey::DefaultEditor));
    BindHubText(page, "installs-col-actions", Tr(LauncherTextKey::MoreActions));

    const auto installs = m_settings.GetEngineInstallationViews();
    const bool empty = installs.empty();
    SetUiClass(&page, "is-empty", empty);
    auto* listView = dynamic_cast<UI::ScrollView*>(page.FindByName("installs-list"));
    auto* items = page.FindByName("installs-items");
    if (listView == nullptr || items == nullptr)
        return;
    UI::ScrollViewOptions scrollOptions;
    scrollOptions.region.padding = { 0.0f, 0.0f };
    scrollOptions.region.border = false;
    scrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    listView->SynchronizeToLayout(scrollOptions);

    float contentHeight = 8.0f;
    for (size_t index = 0u; index < installs.size(); ++index)
    {
        const auto& install = installs[index];
        const std::string path = install.executablePath;
        auto itemDocument = LoadLauncherTemplateTree("InstallRow", "InstallRow-" + std::to_string(index));
        auto* row = itemDocument.root.get();
        if (row == nullptr)
            continue;
        BindHubText(*row, "install-row-version", std::string("Nullus Editor ") +
            (install.versionLabel.empty() ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel));
        BindHubText(*row, "install-row-path", path);
        BindHubText(*row, "install-row-status", Tr(install.isValid
            ? LauncherTextKey::ProjectValid : LauncherTextKey::InvalidInstalledVersion));
        BindHubText(*row, "install-row-default", install.isDefault ? Tr(LauncherTextKey::DefaultEditor) : "");
        BindHubText(*row, "install-row-folder-label", Tr(LauncherTextKey::OpenInstallFolder));
        BindHubText(*row, "install-row-more-label", Tr(LauncherTextKey::MoreActions));
        BindHubImage(*row, "install-row-icon", m_installsIcon, 64u, 64u,
            install.isValid ? LauncherDesign::kColorAccent : LauncherDesign::kColorWarning);
        BindHubImage(*row, "install-row-folder-icon", m_actionIcons.openFolder, 24u, 24u);
        BindHubImage(*row, "install-row-more-icon", m_actionIcons.more, 24u, 24u);
        if (auto* pathLabel = row->FindByName("install-row-path"))
            pathLabel->SetTooltip(path);
        if (auto* versionLabel = row->FindByName("install-row-version"))
            versionLabel->SetTooltip(install.versionLabel);
        SetUiClass(row, "is-invalid", !install.isValid);
        BindHubClick(*row, "install-row-folder", [this, path]
        {
            OpenFolder(std::filesystem::path(path).parent_path());
        });
        if (auto* folderButton = row->FindByName("install-row-folder"))
            folderButton->SetTooltip(Tr(LauncherTextKey::OpenInstallFolder));
        BindHubClick(*row, "install-row-more", [this, path]
        {
            m_openInstallMenu = m_openInstallMenu == path ? std::string{} : path;
        });
        if (auto* moreButton = row->FindByName("install-row-more"))
            moreButton->SetTooltip(Tr(LauncherTextKey::MoreActions));
        items->AddChild(std::move(itemDocument.root));
        contentHeight += LauncherDesign::kInstallRowHeight + LauncherDesign::kGapSmall;

        if (!Platform::ArePathsEquivalent(m_openInstallMenu, path))
            continue;
        auto actionsDocument = LoadLauncherTemplateTree("InstallActions", "InstallActions-" + std::to_string(index));
        auto* actions = actionsDocument.root.get();
        if (actions == nullptr)
            continue;
        BindHubText(*actions, "install-set-default-label", Tr(LauncherTextKey::SetAsDefault));
        BindHubText(*actions, "install-relocate-label", Tr(LauncherTextKey::RelocateInstall));
        BindHubText(*actions, "install-remove-record-label", Tr(LauncherTextKey::RemoveInstallRecord));
        BindHubText(*actions, "install-remove-note", Tr(LauncherTextKey::InstallFilesRemain));
        SetUiClass(actions->FindByName("install-relocate"), "hidden", install.isValid);
        BindHubClick(*actions, "install-set-default", [this, path]
        {
            if (m_settings.SetDefaultEngineExecutablePath(path) && m_settings.Save())
            {
                RefreshInstallViews();
                m_error.clear();
                m_status = Tr(LauncherTextKey::DefaultEditor);
            }
        });
        if (auto* setDefault = actions->FindByName("install-set-default"))
            setDefault->SetEnabled(install.isValid && !install.isDefault);
        BindHubClick(*actions, "install-relocate", [this, path]
        {
            m_relocateInstallPath = path;
            m_relocateInstallDialog = std::make_unique<Dialogs::OpenFileDialog>(
                Tr(LauncherTextKey::RelocateInstall), path,
                std::vector<std::string>{ "Executable", std::string(Platform::GetNativeExecutableFilePattern()) });
        });
        BindHubClick(*actions, "install-remove-record", [this, path]
        {
            if (m_settings.RemoveEngineExecutablePath(path) && m_settings.Save())
            {
                RefreshInstallViews();
                m_openInstallMenu.clear();
                m_error.clear();
                m_status = Tr(LauncherTextKey::RemoveInstallRecord);
            }
            else
                m_error = Tr(LauncherTextKey::SaveFailed);
        });
        items->AddChild(std::move(actionsDocument.root));
        contentHeight += 48.0f;
    }
    listView->SetContentExtent({ 0.0f, contentHeight });
    document.ApplyStyles();
    if (auto* emptyState = page.FindByName("installs-empty-state"))
        emptyState->SetVisible(empty);
    if (auto* listContent = page.FindByName("installs-list-content"))
        listContent->SetVisible(!empty);
    parent.AddChild(std::move(document.root));
}

void LauncherPanel::EnsureTemplatesLoaded()
{
    if (m_templatesLoaded)
        return;

    m_templatesLoaded = true;
    std::error_code errorCode;
    const auto resolvedPath = std::filesystem::canonical(m_templateRoot, errorCode);
    if (!errorCode && NLS::Core::FilesystemQuery::Exists(resolvedPath).value)
        m_templates.LoadTemplates(resolvedPath);
    else
        NLS_LOG_WARNING("TemplateManager: Templates directory not found at " + m_templateRoot.string());
}

void LauncherPanel::BuildTemplatesPageDocument(UI::UIElement& parent, const float width, const float height)
{
    EnsureTemplatesLoaded();
    (void)height;
    auto document = LoadLauncherPage("Templates");
    if (document.root == nullptr)
        return;
    auto& page = *document.root;
    SetUiClass(&page, "is-compact", width < LauncherDesign::kCompactPageBreakpoint);
    BindHubImage(page, "templates-empty-icon", m_actionIcons.templates, 48u, 48u,
        LauncherDesign::kColorTextSecondary);
    BindHubText(page, "templates-page-title", Tr(LauncherTextKey::TemplatesTitle));
    BindHubText(page, "templates-page-subtitle", Tr(LauncherTextKey::TemplatesSubtitle));
    BindHubText(page, "templates-new-project-label", Tr(LauncherTextKey::NewProject));
    BindHubImage(page, "templates-new-project-icon", m_actionIcons.add, 24u, 24u);
    BindHubClick(page, "templates-new-project", [this]
    {
        m_view = View::NewProject;
        m_error.clear();
    });
    const auto& templates = m_templates.GetTemplates();
    SetUiClass(&page, "is-empty", templates.empty());
    BindHubText(page, "templates-empty-label", Tr(LauncherTextKey::TemplatesEmpty));
    auto* list = dynamic_cast<UI::ScrollView*>(page.FindByName("templates-list"));
    auto* items = page.FindByName("templates-items");
    if (list == nullptr || items == nullptr)
        return;
    UI::ScrollViewOptions options;
    options.region.padding = { 0.0f, LauncherDesign::kGapSmall };
    options.region.border = false;
    options.region.backgroundColor = LauncherDesign::kColorMain;
    list->SynchronizeToLayout(options);
    float contentHeight = LauncherDesign::kGapSmall;
    for (size_t index = 0u; index < templates.size(); ++index)
    {
        const auto& projectTemplate = templates[index];
        auto cardDocument = LoadLauncherTemplateTree("TemplateCard", "TemplateCard-" + std::to_string(index));
        auto* card = dynamic_cast<UI::Button*>(cardDocument.root.get());
        if (card == nullptr)
            continue;
        if (static_cast<int>(index) == m_newTemplateIndex)
            card->AddClass("selected");
        BindHubText(*card, "template-card-name", projectTemplate.name);
        BindHubText(*card, "template-card-category", projectTemplate.category);
        BindHubText(*card, "template-card-description", projectTemplate.description);
        BindHubImage(*card, "template-card-icon", m_projectsIcon, 64u, 64u,
            static_cast<int>(index) == m_newTemplateIndex ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
        card->SetTooltip(projectTemplate.description);
        card->AddEventListener(UI::UIEventType::Click, [this, index](UI::UIEvent& event)
        {
            m_newTemplateIndex = static_cast<int>(index);
            m_view = View::NewProject;
            m_error.clear();
            event.StopPropagation();
        });
        items->AddChild(std::move(cardDocument.root));
        contentHeight += LauncherDesign::kTemplateCardHeight + LauncherDesign::kGapSmall;
    }
    // This list scrolls vertically only; its content width should be the viewport width.
    list->SetContentExtent({ 0.0f, contentHeight });
    document.ApplyStyles();
    parent.AddChild(std::move(document.root));
}

void LauncherPanel::BuildSettingsPageDocument(UI::UIElement& parent, const float width, const float height)
{
    auto document = LoadLauncherPage("Settings");
    if (document.root == nullptr)
        return;
    auto& page = *document.root;
    SetUiClass(&page, "is-compact", width < LauncherDesign::kCompactPageBreakpoint);
    BindHubText(page, "settings-page-title", Tr(LauncherTextKey::Settings));
    BindHubText(page, "settings-page-subtitle", Tr(LauncherTextKey::SettingsSubtitle));
    BindHubText(page, "settings-default-editor-title", Tr(LauncherTextKey::DefaultEditor));
    BindHubText(page, "settings-no-editor", Tr(LauncherTextKey::NoInstalledVersions));
    BindHubText(page, "settings-go-installs-label", Tr(LauncherTextKey::GoToInstalls));
    BindHubText(page, "settings-data-title", Tr(LauncherTextKey::SettingsDataLocation));
    BindHubText(page, "settings-open-data-label", Tr(LauncherTextKey::OpenDataFolder));
    BindHubText(page, "settings-hub-version-title", Tr(LauncherTextKey::SettingsHubVersion));
#ifdef NLS_ENGINE_VERSION_STRING
    const std::string versionText = std::string("Nullus Hub ") + NLS_ENGINE_VERSION_STRING;
#else
    const std::string versionText = "Nullus Hub";
#endif
    BindHubText(page, "settings-hub-version-value", versionText);

    const auto validInstalls = GetValidInstalls();
    const bool hasValidInstalls = !validInstalls.empty();
    SetUiClass(page.FindByName("settings-no-editor"), "hidden", hasValidInstalls);
    SetUiClass(page.FindByName("settings-no-editor"), "is-visible", !hasValidInstalls);
    SetUiClass(page.FindByName("settings-go-installs"), "hidden", hasValidInstalls);
    SetUiClass(page.FindByName("settings-default-editor-dropdown"), "hidden", !hasValidInstalls);
    auto* dropdown = dynamic_cast<UI::Dropdown*>(page.FindByName("settings-default-editor-dropdown"));
    if (dropdown != nullptr)
    {
        UI::DropdownOptions options;
        int32_t selectedIndex = -1;
        for (size_t index = 0u; index < validInstalls.size(); ++index)
        {
            const auto& install = validInstalls[index];
            options.items.push_back(install.versionLabel.empty()
                ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel);
            if (install.isDefault)
                selectedIndex = static_cast<int32_t>(index);
        }
        if (hasValidInstalls)
        {
            if (selectedIndex < 0)
                selectedIndex = 0;
            options.selected = selectedIndex;
        }
        else
        {
            options.items.emplace_back(Tr(LauncherTextKey::NoInstalledVersions));
            options.selected = 0;
        }
        (void)dropdown->Synchronize(options);
        dropdown->SetEnabled(hasValidInstalls);
        if (hasValidInstalls)
            dropdown->SetTooltip(validInstalls[static_cast<size_t>(selectedIndex)].executablePath);
        dropdown->AddEventListener(UI::UIEventType::ValueChanged, [this, validInstalls](UI::UIEvent& event)
        {
            if (const auto* control = dynamic_cast<const UI::Dropdown*>(event.target))
            {
                const int32_t selected = control->GetSelected();
                if (selected >= 0 && static_cast<size_t>(selected) < validInstalls.size())
                {
                    const auto& executable = validInstalls[static_cast<size_t>(selected)].executablePath;
                    if (!m_settings.SetDefaultEngineExecutablePath(executable) || !m_settings.Save())
                    {
                        m_error = Tr(LauncherTextKey::SaveFailed);
                        return;
                    }
                    RefreshInstallViews();
                    m_status = Tr(LauncherTextKey::DefaultEditor);
                    m_error.clear();
                }
            }
        });
    }
    BindHubClick(page, "settings-go-installs", [this] { m_view = View::Installs; });

    std::error_code pathError;
    auto dataPath = std::filesystem::absolute(m_settings.GetFilePath(), pathError).parent_path();
    if (pathError)
        dataPath = std::filesystem::current_path(pathError);
    BindHubText(page, "settings-data-path", dataPath.string());
    if (auto* pathLabel = page.FindByName("settings-data-path"))
        pathLabel->SetTooltip(dataPath.string());
    BindHubClick(page, "settings-open-data", [this, dataPath] { OpenFolder(dataPath); });
    if (auto* scroll = dynamic_cast<UI::ScrollView*>(page.FindByName("settings-content")))
    {
        UI::ScrollViewOptions options;
        options.region.padding = { 0.0f, 0.0f };
        options.region.border = false;
        options.region.backgroundColor = LauncherDesign::kColorMain;
        scroll->SynchronizeToLayout(options);
    }
    document.ApplyStyles();
    parent.AddChild(std::move(document.root));
}

void LauncherPanel::BuildNewProjectPageDocument(UI::UIElement& parent, const float width, const float height)
{
    EnsureTemplatesLoaded();
    auto document = LoadLauncherPage("NewProject");
    if (document.root == nullptr)
        return;
    auto& page = *document.root;
    SetUiClass(&page, "is-compact", width < LauncherDesign::kWizardStackBreakpoint);
    SetUiClass(&page, "is-short", height < LauncherDesign::kWizardShortPageBreakpoint);
    const auto& templates = m_templates.GetTemplates();
    const auto* selectedTemplate = GetSelectedTemplate();

    BindHubText(page, "new-project-back-label", Tr(LauncherTextKey::ProjectsTitle));
    BindHubImage(page, "new-project-back-icon", m_actionIcons.back, 24u, 24u);
    BindHubText(page, "new-project-page-title", Tr(LauncherTextKey::NewProjectTitle));
    BindHubText(page, "new-project-page-subtitle", Tr(LauncherTextKey::SelectTemplate));
    BindHubClick(page, "new-project-back", [this]
    {
        m_view = View::Projects;
        m_error.clear();
    });

    const std::string allCategory(Tr(LauncherTextKey::AllTemplates));
    std::vector<std::string> categories{ allCategory };
    for (const auto& projectTemplate : templates)
    {
        if (std::find(categories.begin(), categories.end(), projectTemplate.category) == categories.end())
            categories.push_back(projectTemplate.category);
    }
    if (auto* categoryBar = page.FindByName("template-category-bar"))
    {
        for (size_t index = 0u; index < categories.size(); ++index)
        {
            const std::string category = categories[index];
            const bool all = index == 0u;
            const bool selected = all ? m_newCategory.empty() : m_newCategory == category;
            auto categoryDocument = LoadLauncherTemplateTree("TemplateCategory", "TemplateCategory-" + std::to_string(index));
            auto* button = categoryDocument.root.get();
            if (button == nullptr)
                continue;
            if (all)
                button->AddClass("is-all-category");
            if (selected)
                button->AddClass("selected");
            BindHubText(*button, "template-category-label", category);
            button->SetTooltip(category);
            BindHubClick(*button, "template-category", [this, category, all]
            {
                m_newCategory = all ? std::string{} : category;
                m_error.clear();
            });
            categoryBar->AddChild(std::move(categoryDocument.root));
        }
    }

    if (page.FindByName("template-search") != nullptr)
        BindHubTextField(page, "template-search", m_templateSearch, Tr(LauncherTextKey::SearchTemplates),
            [this](const std::string_view value)
            {
                m_templateSearch.assign(value);
                m_error.clear();
            });
    BindHubImage(page, "template-search-icon", m_searchIcon, 24u, 24u, LauncherDesign::kColorTextSecondary);

    auto* templateList = dynamic_cast<UI::ScrollView*>(page.FindByName("template-list"));
    auto* templateItems = page.FindByName("template-items");
    if (templateList == nullptr || templateItems == nullptr)
        return;
    UI::ScrollViewOptions templateScrollOptions;
    templateScrollOptions.region.padding = { 0.0f, 0.0f };
    templateScrollOptions.region.border = false;
    templateScrollOptions.region.backgroundColor = LauncherDesign::kColorMain;
    templateList->SynchronizeToLayout(templateScrollOptions);

    const std::string searchText = LowerAscii(m_templateSearch);
    size_t visibleTemplateCount = 0u;
    float templateContentHeight = 8.0f;
    for (size_t index = 0u; index < templates.size(); ++index)
    {
        const auto& projectTemplate = templates[index];
        if (!m_newCategory.empty() && projectTemplate.category != m_newCategory)
            continue;
        if (!searchText.empty() && LowerAscii(projectTemplate.name).find(searchText) == std::string::npos &&
            LowerAscii(projectTemplate.description).find(searchText) == std::string::npos)
            continue;

        auto cardDocument = LoadLauncherTemplateTree("ProjectTemplateOption", "NewProjectTemplate-" + std::to_string(index));
        auto* card = cardDocument.root.get();
        if (card == nullptr)
            continue;
        const bool selected = static_cast<int>(index) == m_newTemplateIndex;
        if (selected)
            card->AddClass("selected");
        BindHubText(*card, "template-card-name", projectTemplate.name);
        BindHubText(*card, "template-card-category", projectTemplate.category);
        BindHubText(*card, "template-card-description", projectTemplate.description);
        BindHubImage(*card, "template-card-icon", m_projectsIcon, 64u, 64u,
            selected ? LauncherDesign::kColorAccent : LauncherDesign::kColorTextSecondary);
        card->SetTooltip(projectTemplate.description);
        card->AddEventListener(UI::UIEventType::Click, [this, index](UI::UIEvent& event)
        {
            m_newTemplateIndex = static_cast<int>(index);
            m_error.clear();
            event.StopPropagation();
        });
        templateItems->AddChild(std::move(cardDocument.root));
        templateContentHeight += 76.0f + LauncherDesign::kGapSmall;
        ++visibleTemplateCount;
    }
    SetUiClass(page.FindByName("template-list-empty"), "is-visible", visibleTemplateCount == 0u);
    BindHubText(page, "template-list-empty", Tr(LauncherTextKey::NoMatchTemplate));
    if (visibleTemplateCount == 0u)
        templateContentHeight = LauncherDesign::kTemplateEmptyMessageHeight + 2.0f * LauncherDesign::kGapSmall;
    templateList->SetContentExtent({ 0.0f, templateContentHeight });

    BindHubImage(page, "selected-template-icon", m_projectsIcon, 64u, 64u, LauncherDesign::kColorAccent);
    BindHubText(page, "selected-template-name", selectedTemplate ? selectedTemplate->name : Tr(LauncherTextKey::SelectTemplate));
    BindHubText(page, "selected-template-category", selectedTemplate ? selectedTemplate->category : std::string{});
    BindHubText(page, "selected-template-description", selectedTemplate ? selectedTemplate->description : std::string{});
    if (auto* description = page.FindByName("selected-template-description"))
        description->SetTooltip(selectedTemplate ? selectedTemplate->description : std::string{});

    const auto validInstalls = GetValidInstalls();
    const bool hasValidInstalls = !validInstalls.empty();
    SetUiClass(page.FindByName("new-project-no-editor-warning"), "hidden", hasValidInstalls);
    BindHubImage(page, "new-project-no-editor-icon", m_actionIcons.statusWarning, 24u, 24u,
        LauncherDesign::kColorWarning);
    BindHubText(page, "new-project-no-editor-title", Tr(LauncherTextKey::WizardNoEditorVersionsTitle));
    BindHubText(page, "new-project-no-editor-body", Tr(LauncherTextKey::WizardNoEditorVersionsBody));
    BindHubText(page, "new-project-go-installs-label", Tr(LauncherTextKey::GoToInstalls));
    BindHubClick(page, "new-project-go-installs", [this]
    {
        m_view = View::Installs;
        m_error.clear();
    });

    BindHubText(page, "new-project-name-label", Tr(LauncherTextKey::ProjectName));
    BindHubText(page, "new-project-location-label", Tr(LauncherTextKey::Location));
    BindHubText(page, "new-project-location-hint", Tr(LauncherTextKey::ProjectLocationHint));
    BindHubText(page, "new-project-editor-label", Tr(LauncherTextKey::EditorVersion));
    BindHubText(page, "new-project-editor-hint", Tr(LauncherTextKey::WizardNoEditorVersionsBody));
    BindHubText(page, "new-project-template-compatibility", selectedTemplate
        ? Tr(LauncherTextKey::TemplateEditorInfo) : Tr(LauncherTextKey::NoMatchTemplate));
    SetUiClass(page.FindByName("new-project-editor-hint"), "hidden", hasValidInstalls);

    const std::string computedPath = (std::filesystem::path(m_newLocation) / m_newName).lexically_normal().string();
    const std::string finalPath = m_newLocationDraftActive ? m_newLocationDraft : computedPath;
    BindHubTextField(page, "new-project-name", m_newName, Tr(LauncherTextKey::ProjectName), [this](const std::string_view value)
    {
        m_newName.assign(value);
        m_newLocationDraft.clear();
        m_newLocationDraftActive = false;
        m_error.clear();
    });
    BindHubTextField(page, "new-project-location", finalPath, Tr(LauncherTextKey::Location), [this](const std::string_view value)
    {
        const std::filesystem::path destination{ std::string(value) };
        m_newLocationDraft.assign(value);
        m_newLocationDraftActive = true;
        if (value.empty())
            m_newLocation.clear();
        else if (!destination.filename().empty() && !destination.parent_path().empty())
        {
            m_newName = destination.filename().string();
            m_newLocation = destination.parent_path().string();
        }
        m_error.clear();
    });
    if (auto* location = page.FindByName("new-project-location"))
        location->SetTooltip(finalPath);
    BindHubText(page, "new-project-browse-label", Tr(LauncherTextKey::Browse));
    BindHubClick(page, "new-project-browse", [this]
    {
        m_locationDialog = std::make_unique<Dialogs::SelectFolderDialog>(
            Tr(LauncherTextKey::SelectLocation), m_newLocation);
    });

    UI::DropdownOptions editorOptions;
    int32_t editorSelection = -1;
    for (size_t index = 0u; index < validInstalls.size(); ++index)
    {
        const auto& install = validInstalls[index];
        editorOptions.items.push_back(install.versionLabel.empty()
            ? std::string(Tr(LauncherTextKey::VersionUnavailable)) : install.versionLabel);
        if (Platform::ArePathsEquivalent(install.executablePath, m_newEditorPath))
            editorSelection = static_cast<int32_t>(index);
    }
    if (validInstalls.empty())
    {
        editorOptions.items.emplace_back(Tr(LauncherTextKey::NoInstalledVersions));
        editorSelection = 0;
    }
    else if (editorSelection < 0)
    {
        editorSelection = 0;
        m_newEditorPath = validInstalls.front().executablePath;
    }
    editorOptions.selected = editorSelection;
    if (auto* editorDropdown = dynamic_cast<UI::Dropdown*>(page.FindByName("new-project-editor-dropdown")))
    {
        (void)editorDropdown->Synchronize(editorOptions);
        editorDropdown->SetEnabled(hasValidInstalls && !m_creationInProgress);
        editorDropdown->SetTooltip(hasValidInstalls ? m_newEditorPath : Tr(LauncherTextKey::NoInstalledVersions));
        editorDropdown->AddEventListener(UI::UIEventType::ValueChanged, [this, validInstalls](UI::UIEvent& event)
        {
            if (const auto* control = dynamic_cast<const UI::Dropdown*>(event.target))
            {
                const int32_t selected = control->GetSelected();
                if (selected >= 0 && static_cast<size_t>(selected) < validInstalls.size())
                {
                    m_newEditorPath = validInstalls[static_cast<size_t>(selected)].executablePath;
                    m_error.clear();
                }
            }
        });
    }

    const ProjectCreationConfig config = BuildProjectCreationConfig();
    const auto validation = ProjectCreationService::Validate(config, selectedTemplate);
    std::string validationText;
    if (!m_error.empty())
        validationText = m_error;
    else if (m_creationInProgress)
        validationText = Tr(LauncherTextKey::CreatingProject);
    else if (hasValidInstalls && !validation.ok)
    {
        validationText = Tr(validation.messageKey);
        if (validation.messageKey == LauncherTextKey::DirExistsPrefix)
            validationText += " " + finalPath;
    }
    BindHubText(page, "new-project-validation", validationText);
    SetUiClass(page.FindByName("new-project-validation"), "is-error", !m_error.empty());
    SetUiClass(page.FindByName("new-project-validation"), "is-visible", !validationText.empty());
    if (auto* validationLabel = page.FindByName("new-project-validation"))
        validationLabel->SetTooltip(validationText);

    SetUiClass(&page, "is-advanced", m_newAdvanced);
    BindHubText(page, "new-project-advanced-label", Tr(LauncherTextKey::Advanced));
    if (auto* chevronHost = page.FindByName("new-project-advanced-chevron"))
    {
        auto arrow = std::make_unique<UI::DisclosureArrow>("advanced-arrow",
            m_newAdvanced ? UI::DisclosureArrowDirection::Up : UI::DisclosureArrowDirection::Down);
        arrow->SetArrowColor(LauncherDesign::kColorTextSecondary);
        arrow->SetLayout(FlexItemLayout(18.0f, 24.0f));
        chevronHost->AddChild(std::move(arrow));
    }
    BindHubClick(page, "new-project-advanced-toggle", [this] { m_newAdvanced = !m_newAdvanced; });

    BindHubText(page, "new-project-resolution-label", Tr(LauncherTextKey::Resolution));
    BindHubTextField(page, "new-project-width", m_newWidthText, "Width",
        [this](const std::string_view value) { m_newWidthText.assign(value); });
    BindHubTextField(page, "new-project-height", m_newHeightText, "Height",
        [this](const std::string_view value) { m_newHeightText.assign(value); });
    const auto& backends = LauncherBackendChoices();
    const std::string backendLabel = backends.empty() ? std::string(Tr(LauncherTextKey::CommonNone)) :
        Render::ToString(backends[static_cast<size_t>((std::max)(0, m_newBackendIndex)) % backends.size()]);
    BindHubText(page, "new-project-backend-label", std::string(Tr(LauncherTextKey::BackendLabel)) + ": " + backendLabel);
    BindHubText(page, "new-project-vsync-label", std::string(Tr(LauncherTextKey::VerticalSynchronization)) + ": " + OnOff(m_newVsync));
    BindHubText(page, "new-project-multisampling-label", std::string(Tr(LauncherTextKey::Multisampling)) + ": " + OnOff(m_newMultisampling));
    SetUiClass(page.FindByName("new-project-vsync"), "is-on", m_newVsync);
    SetUiClass(page.FindByName("new-project-multisampling"), "is-on", m_newMultisampling);
    BindHubClick(page, "new-project-backend", [this, count = backends.size()]
    {
        if (count > 0u)
            m_newBackendIndex = (m_newBackendIndex + 1) % static_cast<int>(count);
    });
    BindHubClick(page, "new-project-vsync", [this] { m_newVsync = !m_newVsync; });
    BindHubClick(page, "new-project-multisampling", [this] { m_newMultisampling = !m_newMultisampling; });

    BindHubText(page, "new-project-cancel-label", Tr(LauncherTextKey::Cancel));
    BindHubText(page, "new-project-create-label", m_creationInProgress
        ? Tr(LauncherTextKey::CreatingProject) : Tr(LauncherTextKey::CreateProject));
    BindHubClick(page, "new-project-cancel", [this]
    {
        m_view = View::Projects;
        m_error.clear();
    });
    BindHubClick(page, "new-project-create", [this] { CreateProject(); });
    SetUiClass(page.FindByName("new-project-create"), "is-disabled",
        !validation.ok || m_creationInProgress);

    const auto setEnabled = [&page, this](const char* name, const bool enabled)
    {
        if (auto* element = dynamic_cast<UI::Button*>(page.FindByName(name)))
            element->SetEnabled(enabled && !m_creationInProgress);
        else if (auto* field = dynamic_cast<UI::TextField*>(page.FindByName(name)))
            field->SetEnabled(enabled && !m_creationInProgress);
    };
    setEnabled("new-project-name", true);
    setEnabled("new-project-location", true);
    setEnabled("new-project-browse", true);
    setEnabled("new-project-advanced-toggle", true);
    setEnabled("new-project-width", true);
    setEnabled("new-project-height", true);
    setEnabled("new-project-backend", !backends.empty());
    setEnabled("new-project-vsync", true);
    setEnabled("new-project-multisampling", true);
    setEnabled("new-project-cancel", true);
    setEnabled("new-project-create", validation.ok);

    if (auto* detailScroll = dynamic_cast<UI::ScrollView*>(page.FindByName("new-project-detail-scroll")))
    {
        UI::ScrollViewOptions options;
        options.region.padding = { 0.0f, 0.0f };
        options.region.border = false;
        options.region.backgroundColor = LauncherDesign::kColorMain;
        detailScroll->SynchronizeToLayout(options);
        const float detailContentExtent = height < LauncherDesign::kWizardShortPageBreakpoint
            ? LauncherDesign::kWizardShortDetailsContentExtent
            : LauncherDesign::kWizardDetailsContentExtent;
        detailScroll->SetContentExtent({ 0.0f, detailContentExtent + (m_newAdvanced ? 224.0f : 0.0f) });
    }
    document.ApplyStyles();
    const auto bindScrollbar = [&page](const char* scrollViewName, const char* scrollbarName)
    {
        auto* scrollView = dynamic_cast<UI::ScrollView*>(page.FindByName(scrollViewName));
        auto* scrollbar = dynamic_cast<UI::Scroller*>(page.FindByName(scrollbarName));
        if (scrollView != nullptr && scrollbar != nullptr)
            scrollbar->BindScrollView(scrollView);
    };
    bindScrollbar("template-list", "template-list-scrollbar");
    bindScrollbar("new-project-detail-scroll", "new-project-detail-scrollbar");
    parent.AddChild(std::move(document.root));
}

void Launcher::ApplyUiCursor(const UI::UICursor cursor)
{
    if (!m_window)
        return;
    Cursor::ECursorShape shape = Cursor::ECursorShape::ARROW;
    switch (cursor)
    {
    case UI::UICursor::Text: shape = Cursor::ECursorShape::IBEAM; break;
    case UI::UICursor::Pointer: shape = Cursor::ECursorShape::HAND; break;
    case UI::UICursor::Move: shape = Cursor::ECursorShape::PAN_VIEW; break;
    case UI::UICursor::ResizeHorizontal: shape = Cursor::ECursorShape::HRESIZE; break;
    case UI::UICursor::ResizeVertical: shape = Cursor::ECursorShape::VRESIZE; break;
    case UI::UICursor::NotAllowed: shape = Cursor::ECursorShape::CROSSHAIR; break;
    case UI::UICursor::Default:
    default: shape = Cursor::ECursorShape::ARROW; break;
    }
    m_window->SetCursorShape(shape);
}

Launcher::~Launcher()
{
    if (m_window && m_dpiChangedListener != InvalidListenerID)
    {
        m_window->DpiChangedEvent.RemoveListener(m_dpiChangedListener);
        m_dpiChangedListener = InvalidListenerID;
    }
    if (m_driver && m_brandTextureView)
        Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, m_brandTextureView);
    if (m_driver && m_projectsIconView)
        Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, m_projectsIconView);
    if (m_driver && m_installsIconView)
        Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, m_installsIconView);
    if (m_driver && m_settingsIconView)
        Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, m_settingsIconView);
    if (m_driver && m_searchIconView)
        Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, m_searchIconView);
    if (m_driver)
    {
        for (auto& view : m_actionIconViews)
        {
            if (view)
                Render::DriverUIAccess::ReleaseUiTextureView(*m_driver, view);
        }
    }
}

void Launcher::RegisterProject(const std::string& path)
{
    if (m_mainPanel) m_mainPanel->RegisterProject(path);
}

void Launcher::SetupContext()
{
    const auto setupStartedAt = std::chrono::steady_clock::now();
    auto previousStageAt = setupStartedAt;
    const auto logStartupStage = [&previousStageAt](const std::string_view stage)
    {
        const auto now = std::chrono::steady_clock::now();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - previousStageAt).count();
        NLS_LOG_INFO("Launcher startup [" + std::string(stage) + "]: " + std::to_string(elapsedMs) + " ms");
        previousStageAt = now;
    };

    const auto assetsRoot = ResolveLauncherAssetsRoot();
    const auto engineAssetsRoot = EnsureTrailingPathSeparator(assetsRoot / "Engine");
    ShaderManager::ProvideAssetPaths({}, engineAssetsRoot);
    GetLauncherLocalization().Load(assetsRoot / "Localization" / "Launcher", ResolveLauncherLocale());

    LauncherSettings startupSettings(ResolveLauncherDataPath("launcher.ini"));
    startupSettings.Load();
    logStartupStage("assets, localization, and preferences");
    const auto& windowPreferences = startupSettings.GetHubPreferences();
    Windowing::DeviceSettings deviceSettings;
    Windowing::WindowSettings windowSettings;
    windowSettings.title = Tr(LauncherTextKey::LauncherTitle);
    // Saved geometry is in logical points so it keeps its proportions on every display scale. A file
    // written before that change holds client pixels; it keeps its pixel size for this run and is
    // rewritten in points by the first save.
    const bool geometryInPoints = windowPreferences.windowGeometryInPoints;
    // The minimum tracks the compact-layout breakpoint: a narrower window would force the
    // toolbar to reflow even though the user only resized to the smallest allowed size.
    const int minimumWidthPoints = static_cast<int>(LauncherDesign::kMinimumWindowWidth);
    const int minimumHeightPoints = static_cast<int>(LauncherDesign::kMinimumWindowHeight);
    const int startupWidth = (std::clamp)(windowPreferences.windowWidth, minimumWidthPoints, 7680);
    const int startupHeight = (std::clamp)(windowPreferences.windowHeight, minimumHeightPoints, 4320);
    windowSettings.width = static_cast<uint16_t>(startupWidth);
    windowSettings.height = static_cast<uint16_t>(startupHeight);
    windowSettings.minimumWidth = static_cast<int16_t>(minimumWidthPoints);
    windowSettings.minimumHeight = static_cast<int16_t>(minimumHeightPoints);
    windowSettings.maximized = windowPreferences.windowMaximized;
    windowSettings.resizable = true;
    windowSettings.decorated = true;
    windowSettings.visible = false;
    if (m_backendOverride.has_value())
    {
        m_graphicsBackend = m_backendOverride.value();
    }
    else
    {
        m_graphicsBackend = Render::GetPlatformDefaultGraphicsBackend();
    }
    windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

    Render::DriverSettings driverSettings;
    driverSettings.graphicsBackend = m_graphicsBackend;
    driverSettings.rhiThreadMode = Render::RhiThreadModePreference::BackendDefault;
    if (m_renderDocOverride.has_value() &&
        (m_renderDocOverride->enabled || m_renderDocOverride->startupCaptureAfterFrames > 0))
    {
        driverSettings.renderDoc = m_renderDocOverride.value();
    }

    m_device = std::make_unique<NLS::Context::Device>(deviceSettings);
    m_window = std::make_unique<Windowing::Window>(*m_device, windowSettings);
    const std::filesystem::path brandMarkPath = assetsRoot / "Editor" / "Icons" /
        std::string(kLauncherIconBrandMark);
    m_window->SetIcon(brandMarkPath.string());
    if (!m_window->SetBorderColor(LauncherDesign::kColorMain))
        NLS_LOG_WARNING("Launcher: native window border color could not be applied.");
    if (!m_window->SetTitleBarColors(LauncherDesign::kColorMain, LauncherDesign::kColorText))
        NLS_LOG_WARNING("Launcher: native title-bar colors are unavailable on this platform or OS version.");

    // The window was created with point-sized numbers; on a scaled monitor its client area has to grow
    // by the same factor so the logical extent the UI lays out in is the one the preferences stored.
    SyncWindowSizeLimits();
    if (geometryInPoints)
    {
        const auto scale = ResolveViewScale();
        m_window->SetSize(
            static_cast<uint16_t>(std::lround(static_cast<float>(startupWidth) * scale.clientPerPoint)),
            static_cast<uint16_t>(std::lround(static_cast<float>(startupHeight) * scale.clientPerPoint)));
    }

    const auto monSize = m_device->GetMonitorSize();
    const auto winSize = m_window->GetSize();
    m_window->SetPosition(static_cast<int16_t>(monSize.x / 2 - winSize.x / 2),
        static_cast<int16_t>(monSize.y / 2 - winSize.y / 2));
    // Keep the native window hidden until the first Launcher frame is ready to present. Focus is applied
    // immediately after that frame in Run(), once the window becomes visible.
    driverSettings.window = m_window.get();

    m_driver = std::make_unique<Render::Driver>(driverSettings);
    if (m_driver == nullptr || m_driver->GetActiveGraphicsBackend() == Render::EGraphicsBackend::NONE)
        throw std::runtime_error("Launcher startup failed: could not create a usable phase-1 RHI device.");

    NLS::Core::ServiceLocator::Provide<Render::Driver>(*m_driver);

    const auto initialFramebufferSize = m_window->GetFramebufferSize();
    if (!m_driver->CreatePlatformSwapchain(
		*m_window,
        static_cast<uint32_t>(initialFramebufferSize.x),
        static_cast<uint32_t>(initialFramebufferSize.y),
        true))
    {
        throw std::runtime_error("Launcher startup failed: CreatePlatformSwapchain returned false.");
    }
    m_lastSwapchainFramebufferWidth = static_cast<uint32_t>(initialFramebufferSize.x);
    m_lastSwapchainFramebufferHeight = static_cast<uint32_t>(initialFramebufferSize.y);
    logStartupStage("window, driver, and swapchain");

    const std::filesystem::path uiFontPath = assetsRoot / "Editor" / "Fonts" / "inter" / "inter-regular.ttf";
    UI::SetSharedUIFontAtlasFontPath(uiFontPath);
    auto& uiFontAtlas = UI::GetSharedUIFontAtlas();
    if (!uiFontAtlas.LoadFontFromFile(uiFontPath))
        NLS_LOG_WARNING("Launcher: could not load the bundled Launcher UI font.");
    // Same ordered fallback chain as the Editor and Game: Add keeps the face
    // behind any future fallback instead of replacing the chain.
    if (const auto systemCjkFont = Platform::FindSystemCjkFont(); systemCjkFont.has_value() &&
        !uiFontAtlas.AddFallbackFontFromFile(*systemCjkFont))
    {
        NLS_LOG_WARNING("Launcher: could not load the system CJK fallback font.");
    }
    logStartupStage("font loading");
    m_driver->SetSwapchainWillResizeCallback([this]()
    {
        Render::DriverUIAccess::NotifyUiOverlaySwapchainWillResize(*m_driver);
    });

    m_inputManager = std::make_unique<Windowing::InputManager>(*m_window);
    NLS::Core::ServiceLocator::Provide<Windowing::InputManager>(*m_inputManager);
    NLS::Core::ServiceLocator::Provide<Windowing::Window>(*m_window);
    NLS::Core::ServiceLocator::Provide<Core::ShaderManager>(m_shaderManager);

    m_brandTextureResource = Render::TextureLoader::CreateFromImageFile(
        brandMarkPath.string(),
        Render::ETextureFilteringMode::LINEAR,
        Render::ETextureFilteringMode::LINEAR,
        false);
    m_brandTextureView = m_brandTextureResource != nullptr
        ? m_brandTextureResource->GetOrCreateExplicitTextureView("Launcher.BrandTexture")
        : nullptr;
    if (m_brandTextureView)
    {
        m_brandTextureWidth = m_brandTextureResource->width;
        m_brandTextureHeight = m_brandTextureResource->height;
        m_brandTextureId = Render::DriverUIAccess::RegisterUiTextureView(*m_driver, m_brandTextureView,
            UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
    }

    // Navigation icons go through the same texture/UV image path the editor icon painter uses: an icon asset is
    // loaded once, registered as a UI texture view, and composed as an Image. No line-art fallback is used when the
    // asset exists.
    const auto loadNavigationIcon = [&](std::string_view generatedFileName, const char* viewName,
        std::shared_ptr<Render::RHITextureView>& view, Render::Texture2D*& texture) -> UI::UiTextureId
    {
        const auto path = assetsRoot / "Editor" / "Icons" / std::string(generatedFileName);
        texture = Render::TextureLoader::CreateFromImageFile(path.string(),
            Render::ETextureFilteringMode::LINEAR, Render::ETextureFilteringMode::LINEAR, false);
        if (texture == nullptr)
            return {};
        view = texture->GetOrCreateExplicitTextureView(viewName);
        if (!view)
            return {};
        return Render::DriverUIAccess::RegisterUiTextureView(*m_driver, view,
            UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
    };
    m_projectsIcon = loadNavigationIcon(kLauncherIconNavProjects,
        "Launcher.ProjectsIcon", m_projectsIconView, m_projectsIconTexture);
    m_installsIcon = loadNavigationIcon(kLauncherIconNavInstalls,
        "Launcher.InstallsIcon", m_installsIconView, m_installsIconTexture);
    m_settingsIcon = loadNavigationIcon(kLauncherIconNavSettings,
        "Launcher.SettingsIcon", m_settingsIconView, m_settingsIconTexture);
    m_searchIcon = loadNavigationIcon(kLauncherIconSearch,
        "Launcher.SearchIcon", m_searchIconView, m_searchIconTexture);

    const auto loadActionIcon = [&](std::string_view generatedFileName, const char* viewName)
    {
        std::shared_ptr<Render::RHITextureView> view;
        Render::Texture2D* texture = nullptr;
        const UI::UiTextureId icon = loadNavigationIcon(
            generatedFileName, viewName, view, texture);
        m_actionIconViews.push_back(std::move(view));
        m_actionIconTextures.push_back(texture);
        return icon;
    };
    m_actionIconIds.openFolder = loadActionIcon(kLauncherIconOpenFolder, "Launcher.OpenFolderIcon");
    m_actionIconIds.back = loadActionIcon(kLauncherIconChevronLeft, "Launcher.BackIcon");
    m_actionIconIds.add = loadActionIcon(kLauncherIconPlus, "Launcher.AddIcon");
    m_actionIconIds.templates = loadActionIcon(kLauncherIconNavTemplates, "Launcher.TemplatesIcon");
    m_actionIconIds.listView = loadActionIcon(kLauncherIconListView, "Launcher.ListViewIcon");
    m_actionIconIds.gridView = loadActionIcon(kLauncherIconGridView, "Launcher.GridViewIcon");
    m_actionIconIds.starOutline = loadActionIcon(kLauncherIconStarOutline, "Launcher.StarOutlineIcon");
    m_actionIconIds.starFilled = loadActionIcon(kLauncherIconStarFilled, "Launcher.StarFilledIcon");
    m_actionIconIds.more = loadActionIcon(kLauncherIconMore, "Launcher.MoreIcon");
    m_actionIconIds.statusValid = loadActionIcon(kLauncherIconStatusValid, "Launcher.StatusValidIcon");
    m_actionIconIds.statusWarning = loadActionIcon(kLauncherIconStatusWarning, "Launcher.StatusWarningIcon");
    logStartupStage("icon loading");

    auto panel = std::make_unique<LauncherPanel>(m_readyToGo, m_projectPath, m_projectName,
        m_editorExecutablePath, m_templateManager, assetsRoot / "Templates", m_window.get(), m_brandTextureId,
        m_brandTextureWidth, m_brandTextureHeight, m_projectsIcon, m_installsIcon, m_settingsIcon, m_searchIcon,
        m_actionIconIds);
    m_mainPanel = panel.get();
    // The panel owns the style pass from here on: rows the grid builds while arranging (after
    // BuildContent applied the sheet) are only styled if the panel re-resolves them per frame.
    const auto launcherStylePath = assetsRoot / "Launcher" / "Launcher.nss";
    std::vector<UI::UIStyleDiagnostic> styleDiagnostics;
    if (auto launcherStyleSheet = UI::UIStyleSheet::LoadFromFile(launcherStylePath, &styleDiagnostics))
    {
        panel->SetStyleSheet(
            std::make_shared<const UI::UIStyleSheet>(std::move(*launcherStyleSheet)));
    }
    else
    {
        NLS_LOG_ERROR("Launcher: failed to load UI style sheet " + launcherStylePath.string());
    }
    m_registry.Add(std::move(panel));
    m_view = std::make_unique<UI::PanelView>(*m_mainPanel, UI::EntityId{ 1u, 1u });
    m_view->SetBackend(std::make_unique<LauncherWindowBackend>(*m_mainPanel,
        *m_window, UI::EntityId{ 1u, 1u }));
    m_mainPanel->SetCursorChangedCallback([this](const UI::UICursor cursor) { ApplyUiCursor(cursor); });
    Engine::InstallRuntimeUIStyleAssetResolver();
    const auto initialScale = ResolveViewScale();
    m_clientPerPoint = initialScale.clientPerPoint;
    const auto initialSize = initialScale.ToPoints(m_window->GetSize());
    m_view->SetRect({ 0.0f, 0.0f, initialSize.x, initialSize.y });
    logStartupStage("panel and first-page setup");
    const auto setupElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - setupStartedAt).count();
    NLS_LOG_INFO("Launcher startup [setup total]: " + std::to_string(setupElapsedMs) + " ms");

    // A monitor change re-derives the point-based limits; layout picks the new scale up on its next frame.
    m_dpiChangedListener = m_window->DpiChangedEvent.AddListener([this](float) { SyncWindowSizeLimits(); });

    // The platform window raises refresh ticks inside its native interactive-resize loop.
    // Render from that host event so the UI keeps updating while the normal loop is suspended.
    m_window->RefreshEvent.AddListener([this]() { RenderNativeResizeFrame(); });
}

void Launcher::RenderFrame(const bool dispatchInput)
{
    const bool pendingOperationsChanged = m_mainPanel != nullptr && m_mainPanel->ProcessPendingOperations();
    const auto scale = ResolveViewScale();
    m_clientPerPoint = scale.clientPerPoint;
    // Layout runs in logical points; the overlay magnifies by the resolved pixel scale.
    const auto size = scale.ToPoints(m_window->GetSize());
    const auto framebuffer = m_window->GetFramebufferSize();
    if (framebuffer.x > 0.0f && framebuffer.y > 0.0f)
    {
        const auto width = static_cast<uint32_t>(framebuffer.x);
        const auto height = static_cast<uint32_t>(framebuffer.y);
        if (width != m_lastSwapchainFramebufferWidth || height != m_lastSwapchainFramebufferHeight)
        {
            m_driver->ResizePlatformSwapchain(width, height);
            m_lastSwapchainFramebufferWidth = width;
            m_lastSwapchainFramebufferHeight = height;
        }
    }

    m_view->SetRect({ 0.0f, 0.0f, size.x, size.y });
    LauncherCanvasInputResult inputUpdate;
    if (dispatchInput && m_inputManager && !m_uiPresenter.HasPendingFontSync() &&
        size.x > 0.0f && size.y > 0.0f)
    {
        const auto& input = m_inputManager->GetInputSystem();
        const auto& backend = m_inputManager->GetPlatformBackend();
        const auto clientOrigin = m_window->GetClientOriginOnScreen();
        auto initialPointer = m_inputManager->GetMousePosition();
        inputUpdate = m_canvasInput.Dispatch(*m_view, input, backend.GetTextInput().GetOperations(),
            backend.GetTextInput().GetComposition(), backend.GetMainWindowId(),
            clientOrigin, initialPointer, scale);
    }

    const auto now = std::chrono::steady_clock::now();
    const bool viewportChanged = (!m_hasRenderedUiFrame && !m_uiPresenter.HasPendingFontSync()) ||
        size.x != m_lastUiWindowWidth || size.y != m_lastUiWindowHeight ||
        framebuffer.x != m_lastUiFramebufferWidth || framebuffer.y != m_lastUiFramebufferHeight;
    const auto caretBeforeRender = UI::TextField::GetFocusedCaretClientRect();
    const bool caretRefreshDue = caretBeforeRender.width > 0.0f &&
        now - m_lastUiFrameBuild >= std::chrono::milliseconds(500);
    if (pendingOperationsChanged || inputUpdate.rebuildContent || viewportChanged)
        m_uiNeedsRebuild = true;

    const bool rebuildUi = m_uiNeedsRebuild;
    if (rebuildUi && m_mainPanel)
        m_mainPanel->MarkContentDirty();
    const bool redrawUi = rebuildUi || pendingOperationsChanged || inputUpdate.redraw || viewportChanged || caretRefreshDue;
    const auto uiFrameResult = m_uiPresenter.Render(*m_driver, *m_view, size, framebuffer,
        ++m_frameCounter, rebuildUi, redrawUi, scale.pixelsPerPoint);
    if (uiFrameResult == LauncherUiRenderResult::Published)
    {
        m_uiNeedsRebuild = false;
        m_hasRenderedUiFrame = true;
        m_lastUiWindowWidth = size.x;
        m_lastUiWindowHeight = size.y;
        m_lastUiFramebufferWidth = framebuffer.x;
        m_lastUiFramebufferHeight = framebuffer.y;
        if (rebuildUi)
            m_lastUiFrameBuild = now;
    }
    else if (uiFrameResult == LauncherUiRenderResult::PendingFontUpload)
    {
        // The content tree is already rebuilt. Keep the last published page visible while
        // the glyph atlas catches up, without repeating filesystem/model work each frame.
        m_uiNeedsRebuild = false;
        m_lastUiWindowWidth = size.x;
        m_lastUiWindowHeight = size.y;
        m_lastUiFramebufferWidth = framebuffer.x;
        m_lastUiFramebufferHeight = framebuffer.y;
        if (rebuildUi)
            m_lastUiFrameBuild = now;
    }
    if (dispatchInput && m_inputManager)
    {
        // Register the current caret before a composition starts. The backend
        // caches identical screen rectangles and reapplies them when IMM starts
        // a new session; a window move therefore invalidates the anchor too.
        const auto caret = UI::TextField::GetFocusedCaretClientRect();
        auto& platformInput = m_inputManager->GetPlatformBackend();
        if (caret.width > 0.0f)
        {
            // The caret rect is in logical points; the IME anchor is expected in screen pixels.
            const auto clientOrigin = m_window->GetClientOriginOnScreen();
            platformInput.SetTextInputRect(platformInput.GetMainWindowId(),
                { clientOrigin.x + caret.x * scale.clientPerPoint, clientOrigin.y + caret.y * scale.clientPerPoint },
                caret.height * scale.clientPerPoint);
        }
        else
        {
            platformInput.ClearTextInputRect(platformInput.GetMainWindowId());
        }
    }

    if (m_graphicsBackend != Render::EGraphicsBackend::METAL)
        Render::DriverUIAccess::PresentSwapchain(*m_driver);

    if (dispatchInput && m_inputManager)
        m_inputManager->ClearEvents();
}

UI::UiViewScale Launcher::ResolveViewScale() const
{
    const auto client = m_window->GetSize();
    const auto framebuffer = m_window->GetFramebufferSize();
    return UI::UiViewScale::Resolve(m_window->GetDpiScale(), client.x, framebuffer.x);
}

void Launcher::SyncWindowSizeLimits()
{
    if (m_window == nullptr)
        return;

    const auto scale = ResolveViewScale();
    m_clientPerPoint = scale.clientPerPoint;
    // The native window takes client pixels; the launcher's minimum stays the authored point size.
    const auto toClient = [](const float points, const float clientPerPoint)
    {
        return static_cast<int16_t>(std::lround(points * clientPerPoint));
    };
    m_window->SetMinimumSize(toClient(LauncherDesign::kMinimumWindowWidth, scale.clientPerPoint),
        toClient(LauncherDesign::kMinimumWindowHeight, scale.clientPerPoint));
}

void Launcher::RenderNativeResizeFrame() noexcept
{
    if (m_nativeResizeCallbackException != nullptr || m_isRenderingNativeResizeFrame ||
        m_window == nullptr || m_driver == nullptr || m_view == nullptr ||
        m_mainPanel == nullptr || !m_mainPanel->IsOpened())
    {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const bool nativeResizeInProgress = m_window->IsNativeResizeInProgress();
    constexpr auto kMinimumNativeResizeFrameInterval = std::chrono::milliseconds(16);
    if (nativeResizeInProgress && m_lastNativeResizeFrameTime.time_since_epoch().count() != 0 &&
        now - m_lastNativeResizeFrameTime < kMinimumNativeResizeFrameInterval)
    {
        return;
    }
    m_lastNativeResizeFrameTime = now;

    m_isRenderingNativeResizeFrame = true;
    try
    {
        // The normal Run loop pumps game-thread continuations before rendering each frame.
        // Windows suspends that loop inside its modal sizing loop, so the native refresh
        // callback must keep the same task lane moving or submitted frames can remain queued
        // until the user releases the resize border.
        (void)Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
        RenderFrame(false);
    }
    catch (...)
    {
        m_nativeResizeCallbackException = std::current_exception();
    }
    m_isRenderingNativeResizeFrame = false;
}

LauncherRunResult Launcher::Run()
{
    bool firstFrame = true;
    const auto runStartedAt = std::chrono::steady_clock::now();
    constexpr auto targetFrameInterval = std::chrono::microseconds{ 16'667 };
    while (!m_window->ShouldClose())
    {
        const auto frameStartedAt = std::chrono::steady_clock::now();
        (void)Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
        m_device->PollEvents();
        if (m_nativeResizeCallbackException != nullptr)
        {
            const auto failure = m_nativeResizeCallbackException;
            m_nativeResizeCallbackException = nullptr;
            std::rethrow_exception(failure);
        }
        if (!m_mainPanel || !m_mainPanel->IsOpened())
        {
            m_window->SetShouldClose(true);
            break;
        }

        RenderFrame(true);
        if (firstFrame && m_hasRenderedUiFrame)
        {
            const auto firstFrameMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - runStartedAt).count();
            NLS_LOG_INFO("Launcher startup [first frame presented]: " + std::to_string(firstFrameMs) + " ms");
            m_window->Show();
            m_window->Focus();
            firstFrame = false;
        }

        if (!m_window->ShouldClose())
            std::this_thread::sleep_until(frameStartedAt + targetFrameInterval);
    }
    m_uiPresenter.Release(*m_driver);
    return { m_readyToGo, m_projectPath, m_projectName, m_editorExecutablePath };
}
}
