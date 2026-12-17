#include "Panels/BuildProfilesPanel.h"
#include "Panels/EditorPanelPrimitives.h"

#include "Core/EditorActions.h"
#include "Build/BuildFileUtils.h"
#include "Build/BuildPipelineInternal.h"
#include "Build/IBuildPlatform.h"
#include "Inspector/InspectorValueField.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>

#include <algorithm>
#include <sstream>
#include <type_traits>
#include <utility>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Editor
{
BuildProfilesPanel::BuildProfilesPanel(const std::string& title, bool opened)
    : UI::Panel({.name = title, .identity = "build-profiles", .dock = UI::EPanelDock::Center, .opened = opened})
{
    if (opened) ReloadProfiles();
}

void BuildProfilesPanel::OnOpenChanged(bool opened)
{
    if (opened && !m_dirty) ReloadProfiles();
}

std::filesystem::path BuildProfilesPanel::GetProjectRoot() const
{
    return std::filesystem::path(EDITOR_CONTEXT(projectFilePath)).parent_path();
}

std::filesystem::path BuildProfilesPanel::GetProfilesPath() const
{
    return GetProjectRoot() / NLS::Build::BuildProfilesFileName();
}

void BuildProfilesPanel::ReloadProfiles()
{
    MarkContentDirty();
    m_profileDocuments.clear();
    m_document = {};
    m_diagnostics.clear();
    m_profileIds.clear();

    const auto profilesPath = GetProfilesPath();
    // A fresh project has no profile document; that is the ordinary absence, not an error. The typed query says
    // which one it is instead of collapsing both into a false.
    if (!NLS::Core::FilesystemQuery::IsRegularFile(profilesPath).value)
    {
        // A fresh project has no profile document yet. Synthesize the host
        // default so the panel can show and save a working configuration.
        NLS::Build::BuildProfile profile = NLS::Build::MakeDefaultBuildProfile(
            EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("executable_name", "Game"),
            GetProjectRoot().stem().string(),
            EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("start_scene", std::string {}),
            NLS::Build::DetectHostPlatform(),
            NLS::Build::DetectHostArchitecture(),
            NLS::Build::DetectHostBackend());
        m_document.schemaVersion = 1u;
        m_document.defaultProfileId = profile.id;
        m_selectedProfileId = profile.id;
        m_profileIds.push_back(profile.id);
        m_document.profiles.push_back(std::move(profile));
        m_dirty = true;
        m_statusMessage = "No BuildProfiles.json yet; save to create one.";
        LoadLastReport();
        return;
    }

    if (!NLS::Build::LoadBuildProfiles(profilesPath, m_document, m_diagnostics))
    {
        m_statusMessage = "BuildProfiles.json could not be loaded.";
        return;
    }
    for (const auto& profile : m_document.profiles)
        m_profileIds.push_back(profile.id);
    if (m_selectedProfileId.empty() ||
        std::find(m_profileIds.begin(), m_profileIds.end(), m_selectedProfileId) == m_profileIds.end())
    {
        m_selectedProfileId = m_document.defaultProfileId;
    }
    m_dirty = false;
    m_statusMessage.clear();
    LoadLastReport();
}

void BuildProfilesPanel::LoadLastReport()
{
    MarkContentDirty();
    m_hasLastReport = false;
    const auto candidates = {
        GetProjectRoot() / "Dist" / m_selectedProfileId / "BuildReport.json",
        GetProjectRoot() / "Dist" / "BuildReport.json"};
    for (const auto& candidate : candidates)
    {
        std::string error;
        if (auto report = NLS::Build::BuildReport::Load(candidate, &error); report.has_value())
        {
            m_lastReport = std::move(*report);
            m_hasLastReport = true;
            return;
        }
    }
}

bool BuildProfilesPanel::ValidateForSave(
    const NLS::Build::BuildProfilesDocument& document,
    std::vector<NLS::Build::BuildDiagnostic>& diagnostics)
{
    diagnostics.clear();
    if (document.profiles.empty())
    {
        diagnostics.push_back({
            NLS::Build::DiagnosticSeverity::Error,
            "build-profiles-empty",
            "At least one build profile is required.",
            {}});
        return false;
    }
    for (const auto& profile : document.profiles)
        NLS::Build::ValidateBuildProfile(profile, diagnostics);
    return std::none_of(
        diagnostics.begin(),
        diagnostics.end(),
        [](const NLS::Build::BuildDiagnostic& diagnostic) { return diagnostic.IsError(); });
}

bool BuildProfilesPanel::SaveProfiles()
{
    MarkContentDirty();
    for(auto& [id,source]:m_profileDocuments)
    {
        (void)source->EndEdit();
        std::vector<NLS::Build::BuildDiagnostic> pending;
        if(auto value=NLS::Build::ParseBuildProfile(source->Asset(),pending))
            for(auto& profile:m_document.profiles) if(profile.id==id) {profile=std::move(*value);break;}
    }
    std::vector<NLS::Build::BuildDiagnostic> diagnostics;
    if (!ValidateForSave(m_document, diagnostics))
    {
        m_diagnostics = std::move(diagnostics);
        m_statusMessage = "Fix the profile errors before saving.";
        return false;
    }
    if (!NLS::Build::SaveBuildProfiles(GetProfilesPath(), m_document, diagnostics))
    {
        m_diagnostics = std::move(diagnostics);
        m_statusMessage = "BuildProfiles.json could not be written.";
        return false;
    }
    m_diagnostics.clear();
    m_dirty = false;
    for(auto& [id,source]:m_profileDocuments) source->MarkSaved();
    m_statusMessage = "BuildProfiles.json saved.";
    return true;
}

void BuildProfilesPanel::AddProfile()
{
    MarkContentDirty();
    if (m_newProfileId.empty()) return;
    if (std::find(m_profileIds.begin(), m_profileIds.end(), m_newProfileId) != m_profileIds.end())
    {
        m_statusMessage = "A profile with that id already exists.";
        return;
    }
    auto profile = Build::MakeDefaultBuildProfile(
        EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("executable_name", "Game"), GetProjectRoot().stem().string(),
        EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("start_scene", {}), Build::DetectHostPlatform(),
        Build::DetectHostArchitecture(), Build::DetectHostBackend());
    profile.id = profile.displayName = m_newProfileId;
    m_profileIds.push_back(profile.id);
    m_selectedProfileId = profile.id;
    m_document.profiles.push_back(std::move(profile));
    m_dirty = true;
    m_newProfileId.clear();
    LoadLastReport();
}

void BuildProfilesPanel::EditProfile(const std::string& id, const std::function<void(Build::BuildProfile&)>& edit)
{
    const auto found = std::find_if(m_document.profiles.begin(), m_document.profiles.end(), [&](const auto& item) { return item.id == id; });
    if (found == m_document.profiles.end() || id != m_selectedProfileId) return;
    MarkContentDirty();
    auto& source = m_profileDocuments[id];
    if (!source)
    {
        auto* undo = NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
        source = std::make_unique<SourcePropertyDocument>(undo);
        source->New(Build::SerializeBuildProfile(*found));
        if (!m_dirty) source->MarkSaved();
    }
    auto candidate = *found;
    edit(candidate);
    if (source->BeginEdit("Edit build profile") && source->PreviewEdit(Build::SerializeBuildProfile(candidate)) && source->EndEdit())
    {
        *found = std::move(candidate);
        m_dirty = true;
        m_statusMessage.clear();
    }
    else
    {
        m_statusMessage = source->Error();
        if (source->IsEditing()) (void)source->EndEdit(false);
    }
}

void BuildProfilesPanel::PrepareContent()
{
    if (const auto source = m_profileDocuments.find(m_selectedProfileId); source != m_profileDocuments.end())
        ObserveContent(source->second->Revision());
}

std::unique_ptr<UI::UIElement> BuildProfilesPanel::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "build-profiles-root");
    UI::UILayoutParams rootLayout;
    rootLayout.size = {width, height};
    rootLayout.clipChildren = true;
    root->SetLayout(rootLayout);
    auto list = std::make_unique<UI::ScrollView>("build-profile-fields/" + m_selectedProfileId);
    UI::ScrollViewOptions scroll;
    scroll.region.size = {width, height};
    scroll.region.border = false;
    list->Synchronize(scroll);
    float y = 5;
    auto append = [&](std::unique_ptr<UI::UIElement> element, float x, float w, float h = 26.0f) {
        UI::UILayoutParams layout;
        layout.offsetMin = {x, y};
        layout.size = {(std::max)(0.0f, w), h};
        layout.clipChildren = true;
        element->SetLayout(layout);
        list->AddChild(std::move(element));
    };
    auto row = [&] { y += 30; };
    auto label = [&](std::string key, std::string text) {
        auto element = std::make_unique<UI::Label>(std::move(key));
        element->SetText(std::move(text));
        append(std::move(element), 5, width - 10);
        row();
    };
    auto button = [&](std::string key, std::string text, std::function<void()> action, bool enabled = true, bool selected = false) {
        auto element = std::make_unique<UI::Button>(std::move(key));
        element->SetText(std::move(text));
        element->SetEnabled(enabled);
        element->SetSelected(selected);
        ApplyPanelControl(*element, selected);
        if (enabled) element->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
        append(std::move(element), 5, width - 10);
        row();
    };
    button("reload", "Reload", [this] { ReloadProfiles(); });
    button("save", "Save", [this] { SaveProfiles(); }, m_dirty);
    for (const auto& profile : m_document.profiles)
        button("profile/" + profile.id, profile.id + (profile.id == m_document.defaultProfileId ? " (default)" : ""),
            [this, id = profile.id] { m_selectedProfileId = id; LoadLastReport(); }, true, profile.id == m_selectedProfileId);
    auto name = std::make_unique<UI::TextField>("new-profile");
    UI::TextFieldOptions nameOptions;
    nameOptions.placeholder = "New profile id";
    nameOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    name->Synchronize(m_newProfileId, nameOptions);
    name->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        const bool wasEmpty = m_newProfileId.empty();
        m_newProfileId = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        if (wasEmpty != m_newProfileId.empty())
            MarkContentDirty();
    });
    append(std::move(name), 5, width - 10);
    row();
    button("add-profile", "Add profile", [this] { AddProfile(); }, !m_newProfileId.empty());

    const auto current = std::find_if(m_document.profiles.begin(), m_document.profiles.end(), [&](const auto& profile) {
        return profile.id == m_selectedProfileId;
    });
    if (current != m_document.profiles.end())
    {
        const auto id = current->id;
        if (const auto source = m_profileDocuments.find(id); source != m_profileDocuments.end())
        {
            std::vector<Build::BuildDiagnostic> diagnostics;
            if (auto value = Build::ParseBuildProfile(source->second->Asset(), diagnostics)) *current = std::move(*value);
        }
        auto field = [&]<class T>(const char* title, T value, auto change, std::initializer_list<const char*> choices = {}) {
            const std::string key(title);
            PropertyNode node;
            node.path = PropertyPath(id + "/" + key);
            if constexpr (std::is_same_v<T, std::string>) node.kind = InspectorPropertyKind::String;
            else if constexpr (std::is_same_v<T, bool>) node.kind = InspectorPropertyKind::Boolean;
            else if constexpr (std::is_unsigned_v<T>) node.kind = InspectorPropertyKind::UnsignedInteger32;
            else node.kind = InspectorPropertyKind::SignedInteger32;
            if (choices.size())
            {
                node.kind = InspectorPropertyKind::Choice;
                int32_t index = 0;
                for (const char* option : choices)
                {
                    InspectorPropertyChoice choice;
                    choice.value = std::to_string(index);
                    choice.label = option;
                    choice.typedValue = meta::Variant(index++);
                    node.choices.push_back(std::move(choice));
                }
            }
            auto titleElement = std::make_unique<UI::Label>("label/" + key);
            titleElement->SetText(title);
            append(std::move(titleElement), 5, width * 0.39f);
            auto control = BuildInspectorValueField(node, meta::Variant(value), false,
                [this, id, change](meta::Variant edited, uint64_t) {
                    if (edited.IsValid()) EditProfile(id, [&](Build::BuildProfile& profile) { change(profile, edited.GetValue<T>()); });
                });
            append(std::move(control), width * 0.41f, width * 0.59f - 5);
            row();
        };
        label("profile-heading", "Profile " + id);
        #define PROFILE_FIELD(Label, Name) field(Label, current->Name, [](auto& profile, auto value) { profile.Name = std::move(value); })
        PROFILE_FIELD("Display name", displayName);
        PROFILE_FIELD("Product name", productName);
        PROFILE_FIELD("Company", companyName);
        PROFILE_FIELD("Version", version);
        PROFILE_FIELD("Build number", buildNumber);
        PROFILE_FIELD("Executable name", executableName);
        PROFILE_FIELD("Start scene", startScene);
        PROFILE_FIELD("Icon path", iconPath);
        field("Mode", static_cast<int32_t>(current->mode), [](auto& profile, int32_t value) {
            profile.mode = static_cast<decltype(profile.mode)>(value);
        }, {"Development", "Shipping"});
        field("Platform", static_cast<int32_t>(current->target.platform), [](auto& profile, int32_t value) {
            profile.target.platform = static_cast<decltype(profile.target.platform)>(value);
            profile.target.artifactPlatform = Build::DefaultArtifactPlatform(profile.target.platform);
        }, {"Windows", "Linux", "macOS", "Android", "iOS", "Web", "Unknown"});
        field("Architecture", static_cast<int32_t>(current->target.architecture), [](auto& profile, int32_t value) {
            profile.target.architecture = static_cast<decltype(profile.target.architecture)>(value);
        }, {"x64", "arm64", "Unknown"});
        field("Graphics backend", static_cast<int32_t>(current->target.graphicsBackend), [](auto& profile, int32_t value) {
            profile.target.graphicsBackend = static_cast<decltype(profile.target.graphicsBackend)>(value);
        }, {"DX12", "Vulkan", "Metal", "WebGPU", "OpenGL", "None"});
        PROFILE_FIELD("Minimum OS", target.minimumOSVersion);
        PROFILE_FIELD("Artifact platform", target.artifactPlatform);
        PROFILE_FIELD("Shader target", target.shaderTarget);
        field("Max texture size", current->target.maxTextureSize, [](auto& profile, auto value) {
            profile.target.maxTextureSize = (std::min)(value, static_cast<decltype(value)>(16384));
        });
        Build::RegisterDefaultBuildPlatforms();
        if (const auto* adapter = Build::BuildPlatformRegistry::Get().Find(current->target))
        {
            const auto capability = adapter->GetCapability(current->target);
            label("capability", capability.toolchainAvailable ? "Adapter ready on this host." : capability.reason);
        }
        else label("capability", "No adapter for this target.");
        field("Format", static_cast<int32_t>(current->outputFormat), [](auto& profile, int32_t value) {
            profile.outputFormat = static_cast<decltype(profile.outputFormat)>(value);
        }, {"zip", "tar.zst", "appimage", "dmg", "apk", "aab", "ipa", "directory"});
        PROFILE_FIELD("Output directory", outputDirectory);
        PROFILE_FIELD("Player template", playerTemplatePath);
        PROFILE_FIELD("Signing reference", signingProfile);
        PROFILE_FIELD("Include debug symbols", includeDebugSymbols);
        PROFILE_FIELD("Validate launch", validateLaunchOnBuild);
        #undef PROFILE_FIELD
        auto listField = [&](const char* title, std::vector<std::string> Build::BuildProfile::* member) {
            std::string joined;
            for (const auto& item : (*current).*member)
            {
                if (!joined.empty()) joined += '\n';
                joined += item;
            }
            field(title, std::move(joined), [member](auto& profile, std::string value) {
                auto& paths = profile.*member;
                paths.clear();
                std::istringstream stream(value);
                for (std::string line; std::getline(stream, line);)
                    if (!line.empty()) paths.push_back(std::move(line));
            });
        };
        listField("Keep rules", &Build::BuildProfile::keepAssetPaths);
        listField("Asset packs", &Build::BuildProfile::assetPackSelections);
        button("build", "Build with this profile", [this, id] { if (!m_dirty || SaveProfiles()) EDITOR_EXEC(Build(false, false, id)); });
        button("build-run", "Build and run", [this, id] { if (!m_dirty || SaveProfiles()) EDITOR_EXEC(Build(true, false, id)); });
    }
    if (!m_statusMessage.empty()) label("build-status", m_statusMessage);
    for (size_t i = 0; i < m_diagnostics.size(); ++i)
        label("diagnostic/" + std::to_string(i), m_diagnostics[i].code + " " + m_diagnostics[i].message);
    if (m_hasLastReport)
    {
        label("report", (m_lastReport.succeeded ? "Succeeded " : "Failed ") + m_lastReport.finishedUtc);
        label("report-target", m_lastReport.targetId);
        for (const auto& output : m_lastReport.outputs)
            label("output/" + output.path, output.path + " (" + std::to_string(output.size) + " bytes)");
    }
    list->SetContentExtent({width, y});
    root->AddChild(std::move(list));
    return root;
}
}
