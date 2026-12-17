#include "UI/Documents/VisualTreeAsset.h"

#include "UI/Documents/UIElementFactory.h"
#include "UI/Documents/NxmlTypeRegistry.h"
#include "UI/Documents/NxmlAttributeParser.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Documents/XmlSyntaxTree.h"
#include "UI/Core/UIElement.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/TemplateContainer.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <functional>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <string_view>

namespace NLS::UI
{
namespace
{
    constexpr std::string_view kNxmlNamespace = "nullus:ui";

    std::string LocalName(std::string_view name)
    {
        const auto colon = name.find(':');
        return std::string(colon == std::string_view::npos ? name : name.substr(colon + 1u));
    }

    bool IsCommonAttribute(const std::string_view name)
    {
        return name == "name" || name == "class" || name == "node-guid" || name == "slot" || name == "slot-name" || name == "render-target" || name == "text" || name == "enable" || name == "enabled" || name == "visible" || name == "focusable" || name == "picking-mode" || name == "tooltip" || name == "tabindex" || name == "binding-path" || name == "password-mode" || name == "value" || name == "checked" || name == "selected" || name == "font-asset-id" || name == "font-pixel-size" || name == "font-size" || name == "texture-id" || name == "texture-generation" || name.rfind("layout-", 0u) == 0u || name.rfind("style-", 0u) == 0u || name.rfind("nine-slice-", 0u) == 0u || name.rfind("texture-", 0u) == 0u || name.rfind("font-", 0u) == 0u;
    }

    UIElementType ElementTypeFromNxml(std::string_view tag)
    {
        if (tag == "VisualElement")
            return UIElementType::Panel;
        if (tag == "Label")
            return UIElementType::Text;
        return ElementTypeFromString(tag);
    }

    std::string NormalizedName(std::string_view name)
    {
        std::string result;
        for (const char character : name)
            if (character != '-' && character != '_')
                result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
        return result;
    }

    bool ParseFloatValue(std::string_view text, float& value)
    {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc() && result.ptr == text.data() + text.size() && std::isfinite(value);
    }

    bool ParseBoolValue(std::string_view text, bool& value)
    {
        if (text == "true" || text == "1")
        {
            value = true;
            return true;
        }
        if (text == "false" || text == "0")
        {
            value = false;
            return true;
        }
        return false;
    }

    bool ValidateAttributes(const NxmlTypeDescriptor* descriptor,
        const std::vector<XmlAttribute>& attributes, const std::string& path,
        std::vector<NxmlImportDiagnostic>* diagnostics)
    {
        for (const auto& attribute : attributes)
        {
            const auto name = LocalName(attribute.name);
            if (name == "xmlns" || name.rfind("xmlns:", 0u) == 0u)
                continue;
            bool known = name == "style" || IsCommonAttribute(name);
            if (descriptor != nullptr)
                for (const auto& attributeDescriptor : descriptor->attributes)
                    if (name == attributeDescriptor.name)
                        known = true;
            if (known)
                continue;
            if (diagnostics != nullptr)
                diagnostics->push_back({ path, "unknown NXML attribute: " + attribute.name, true });
            return false;
        }
        return true;
    }

    bool ResolveTemplateNames(XmlNode& root, std::vector<NxmlImportDiagnostic>* diagnostics)
    {
        const auto reject = [diagnostics](const XmlNode& node, std::string reason)
        {
            if (diagnostics)
                diagnostics->push_back({"$.xml:" + std::to_string(node.line) + ":" + std::to_string(node.column), std::move(reason), true});
            return false;
        };
        std::unordered_map<std::string, std::string> sources;
        if (LocalName(root.name) == "NXML")
        {
            for (auto& child : root.children)
            {
                if (child.kind != XmlNode::Kind::Element || LocalName(child.name) != "Template")
                    continue;
                const auto* name = child.FindAttribute("name");
                const auto* source = child.FindAttribute("src");
                if (!name || name->empty() || !source || source->empty())
                    return reject(child, "Template requires name and src");
                if (!sources.emplace(*name, *source).second)
                    return reject(child, "duplicate template name: " + *name);
                child.name = "template";
            }
        }

        const auto visit = [&](const auto& self, XmlNode& node, bool instanceChild) -> bool
        {
            if (node.kind != XmlNode::Kind::Element)
                return true;
            const auto tag = LocalName(node.name);
            if (tag == "Instance")
            {
                const auto* name = node.FindAttribute("template");
                if (!name || name->empty() || node.HasAttribute("src"))
                    return reject(node, "Instance requires template and cannot declare src");
                const auto found = sources.find(*name);
                if (found == sources.end())
                    return reject(node, "unknown template: " + *name);
                node.name = "instance";
                for (auto& attribute : node.attributes)
                    if (attribute.name == "template")
                        attribute = {"src", found->second};
            }
            if (tag == "Style")
                node.name = "style";
            if (const auto* slot = node.FindAttribute("slot"); slot && (!instanceChild || slot->empty()))
                return reject(node, "slot requires a name and a template instance parent");
            if (const auto* name = node.FindAttribute("slot-name"); name && name->empty())
                return reject(node, "slot-name cannot be empty");
            const bool instance = LocalName(node.name) == "template" || node.name == "instance";
            for (auto& child : node.children)
                if (!self(self, child, instance))
                    return false;
            return true;
        };
        return visit(visit, root, false);
    }

    void CollectMetadata(const XmlNode& node, std::vector<std::string>& dependencies,
        std::vector<std::string>& styles, std::vector<std::string>& templates)
    {
        if (node.kind != XmlNode::Kind::Element)
            return;
        const auto tag = LocalName(node.name);
        if (const auto* source = node.FindAttribute("src"); source && !source->empty())
        {
            const auto append = [source](auto& paths)
            {
                if (std::find(paths.begin(), paths.end(), *source) == paths.end())
                    paths.push_back(*source);
            };
            if (tag == "style") append(styles);
            const bool isTemplate = tag == "template" || tag == "instance";
            if (isTemplate)
                append(templates);
            if (tag == "style" || isTemplate || tag == "dependency")
                append(dependencies);
        }
        for (const auto& child : node.children)
            CollectMetadata(child, dependencies, styles, templates);
    }

    bool ApplyAssetAttribute(VisualElementAsset& asset, const std::string& name,
        const std::string& valueText, const std::string& path, std::vector<NxmlImportDiagnostic>* diagnostics)
    {
        if (name == "style")
        {
            std::vector<UIStyleDiagnostic> issues;
            if (!NSSParser::ParseInline(valueText, &issues))
            {
                if (diagnostics)
                    diagnostics->push_back({path + ".style", issues.front().message, true});
                return false;
            }
        }
        if (std::find(asset.authoredAttributes.begin(), asset.authoredAttributes.end(), name) == asset.authoredAttributes.end())
            asset.authoredAttributes.push_back(name);
        if (name == "name")
            asset.name = valueText;
        else if (name == "render-target")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value))
                return false;
            asset.requiresRenderTarget = value;
        }
        else if (name == "class")
        {
            std::string classes = valueText;
            std::replace(classes.begin(), classes.end(), ',', ' ');
            std::string current;
            for (const char character : classes)
            {
                if (std::isspace(static_cast<unsigned char>(character)))
                {
                    if (!current.empty())
                    {
                        asset.classes.push_back(std::move(current));
                        current.clear();
                    }
                }
                else
                    current.push_back(character);
            }
            if (!current.empty())
                asset.classes.push_back(std::move(current));
        }
        else if (name == "node-guid")
        {
            const auto parsed = NLS::Guid::TryParse(valueText);
            if (!parsed.has_value())
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "node-guid is not a valid GUID", true });
                return false;
            }
            asset.nodeGuid = *parsed;
        }
        else if (name == "focusable")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value)) return false;
            asset.focusable = value;
            asset.focusableSpecified = true;
        }
        else if (name == "picking-mode")
        {
            asset.pickingMode = valueText == "Ignore" ? 1 : 0;
            asset.pickingModeSpecified = true;
        }
        else if (name == "tooltip")
            asset.tooltip = valueText;
        else if (name == "tabindex")
        {
            int32_t value = 0;
            const auto result = std::from_chars(valueText.data(), valueText.data() + valueText.size(), value);
            if (result.ec != std::errc() || result.ptr != valueText.data() + valueText.size())
            {
                if (diagnostics)
                    diagnostics->push_back({path + ".tabindex", "expected a signed integer", true});
                return false;
            }
            asset.tabIndex = value;
            asset.tabIndexSpecified = true;
        }
        else if (name == "binding-path")
            asset.bindingPath = valueText;
        else if (name == "enabled" || name == "enable")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value)) return false;
            asset.style.enabled = value;
            asset.hasStyle = true;
        }
        else if (name == "visible")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value)) return false;
            asset.style.visible = value;
            asset.hasStyle = true;
        }
        else if (name == "text")
        {
            asset.text = valueText;
        }
        else if (name == "password-mode")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value))
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid password-mode", true });
                return false;
            }
            asset.passwordMode = value;
            asset.passwordModeSpecified = true;
        }
        else if (name == "value")
        {
            double value = 0.0;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec != std::errc() || result.ptr != valueText.data() + valueText.size())
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid value", true });
                return false;
            }
            asset.value = value;
        }
        else if (name == "checked")
        {
            bool value = false;
            if (!ParseBoolValue(valueText, value))
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid checked", true });
                return false;
            }
            asset.checked = value;
        }
        else if (name == "selected")
        {
            int32_t value = 0;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec != std::errc() || result.ptr != valueText.data() + valueText.size())
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid selected", true });
                return false;
            }
            asset.selected = value;
        }
        else if (name == "font-asset-id")
        {
            uint64_t value = 0u;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec == std::errc() && result.ptr == valueText.data() + valueText.size())
                asset.fontAssetId = value;
        }
        else if (name == "font-pixel-size" || name == "font-size")
        {
            uint32_t value = 16u;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec == std::errc() && result.ptr == valueText.data() + valueText.size())
                asset.fontPixelSize = std::clamp(value, 1u, 65535u);
        }
        else if (name == "font-path" || name == "font-resource-path")
            asset.font.SetResourcePath(valueText);
        else if (name == "texture-id")
        {
            uint64_t value = 0u;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec == std::errc() && result.ptr == valueText.data() + valueText.size())
                asset.textureId = value;
        }
        else if (name == "texture-generation")
        {
            uint32_t value = 0u;
            const auto result = std::from_chars(valueText.data(),
                valueText.data() + valueText.size(), value);
            if (result.ec == std::errc() && result.ptr == valueText.data() + valueText.size())
                asset.textureGeneration = value;
        }
        else if (name.rfind("layout-", 0u) == 0u)
        {
            if (!ApplyNxmlLayoutAttribute(asset.layout, name.substr(7u), valueText))
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid layout attribute: " + name, true });
                return false;
            }
            asset.hasLayout = true;
        }
        else if (name.rfind("nine-slice-", 0u) == 0u)
        {
            float value = 0.0f;
            if (!ParseFloatValue(valueText, value))
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid nine-slice attribute", true });
                return false;
            }
            const auto edge = name.substr(11u);
            if (edge == "left") asset.nineSlice.left = value;
            else if (edge == "top") asset.nineSlice.top = value;
            else if (edge == "right") asset.nineSlice.right = value;
            else if (edge == "bottom") asset.nineSlice.bottom = value;
            asset.hasNineSlice = true;
        }
        else if (name.rfind("style-", 0u) == 0u)
        {
            if (!ApplyNxmlStyleAttribute(asset.style, name.substr(6u), valueText))
            {
                if (diagnostics != nullptr)
                    diagnostics->push_back({ path, "invalid style attribute: " + name, true });
                return false;
            }
            asset.hasStyle = true;
        }
        else
        {
            // Preserve lexical values for the reflected field converter. A string
            // attribute such as "001" must not be normalized to an integer.
            const auto found = std::find_if(asset.attributes.begin(), asset.attributes.end(),
                [&](const NxmlAttribute& entry) { return entry.name == name; });
            if (found == asset.attributes.end())
                asset.attributes.push_back({name, valueText});
            else
                found->value = valueText;
        }
        return true;
    }

    std::optional<std::unique_ptr<VisualElementAsset>> ImportNode(
        const XmlNode& node, const std::string& path,
        std::vector<NxmlImportDiagnostic>* diagnostics)
    {
        if (node.kind != XmlNode::Kind::Element)
            return std::nullopt;
        const auto tag = LocalName(node.name);
        const bool isTemplate = tag == "template" || tag == "instance";
        const auto* reflectedType = isTemplate ? nullptr : NxmlTypeRegistry::Find(tag);
        const auto type = isTemplate || tag == "TemplateContainer"
            ? UIElementType::TemplateContainer : ElementTypeFromNxml(tag);
        if (type == UIElementType::Unknown && reflectedType == nullptr)
        {
            if (diagnostics != nullptr)
                diagnostics->push_back({ path + ".type", "unknown NXML element: " + node.name, true });
            return std::nullopt;
        }

        auto asset = std::make_unique<VisualElementAsset>();
        asset->xmlType = isTemplate ? "TemplateContainer" : tag;
        asset->type = type;
        if (!isTemplate && !ValidateAttributes(reflectedType, node.attributes, path, diagnostics))
            return std::nullopt;
        if (asset->nodeGuid == NLS::Guid::Empty())
            asset->nodeGuid = NLS::Guid::NewDeterministic("nxml-node:" + path);
        for (const auto& attribute : node.attributes)
        {
            if (attribute.name == "xmlns" || attribute.name.starts_with("xmlns:"))
                continue;
            const auto name = LocalName(attribute.name);
            if (isTemplate && name == "src")
            {
                asset->templateSource = attribute.value;
                continue;
            }
            if (!ApplyAssetAttribute(*asset, name, attribute.value, path, diagnostics))
                return std::nullopt;
            if (isTemplate && name != "name" && name != "node-guid")
                asset->templateOverrides.push_back({name, attribute.value});
        }
        if (isTemplate && asset->templateSource.empty())
        {
            if (diagnostics)
                diagnostics->push_back({path, "template requires src", true});
            return std::nullopt;
        }

        for (const auto& child : node.children)
        {
            if (child.kind != XmlNode::Kind::Element)
                continue;
            const auto childTag = LocalName(child.name);
            if (childTag == "texture")
            {
                for (const auto& attr : child.attributes)
                {
                    const auto attrName = LocalName(attr.name);
                    asset->authoredAttributes.push_back("texture-" + attrName);
                    if (attrName == "asset-id")
                    {
                        if (!Guid::TryParse(attr.value).value_or(Guid::Empty()).IsValid())
                        {
                            if (diagnostics)
                                diagnostics->push_back({path + ".texture.assetId", "invalid texture asset ID", true});
                            return std::nullopt;
                        }
                        asset->texture.SetAssetIdString(attr.value);
                    }
                    else if (attrName == "sub-asset-key")
                        asset->texture.SetSubAssetKey(attr.value);
                    else if (attrName == "path" || attrName == "resource-path")
                        asset->texture.SetResourcePath(attr.value);
                }
                continue;
            }
            if (childTag == "font")
            {
                for (const auto& attr : child.attributes)
                {
                    const auto attrName = LocalName(attr.name);
                    asset->authoredAttributes.push_back("font-" + attrName);
                    if (attrName == "asset-id")
                    {
                        if (!Guid::TryParse(attr.value).value_or(Guid::Empty()).IsValid())
                        {
                            if (diagnostics)
                                diagnostics->push_back({path + ".font.assetId", "invalid font asset ID", true});
                            return std::nullopt;
                        }
                        asset->font.SetAssetIdString(attr.value);
                    }
                    else if (attrName == "sub-asset-key")
                        asset->font.SetSubAssetKey(attr.value);
                    else if (attrName == "path" || attrName == "resource-path")
                        asset->font.SetResourcePath(attr.value);
                }
                continue;
            }
            if (childTag == "nine-slice")
            {
                for (const auto& attr : child.attributes)
                {
                    float value = 0.0f;
                    if (!ParseFloatValue(attr.value, value))
                        continue;
                    const auto attrName = NormalizedName(attr.name);
                    asset->authoredAttributes.push_back("nine-slice-" + attrName);
                    if (attrName == "left") asset->nineSlice.left = value;
                    else if (attrName == "top") asset->nineSlice.top = value;
                    else if (attrName == "right") asset->nineSlice.right = value;
                    else if (attrName == "bottom") asset->nineSlice.bottom = value;
                    asset->hasNineSlice = true;
                }
                continue;
            }
            if (childTag == "style" || childTag == "dependency" ||
                childTag == "layout")
                continue;
            auto imported = ImportNode(child, path + ".children[" +
                std::to_string(asset->children.size()) + "]", diagnostics);
            if (!imported.has_value())
                return std::nullopt;
            asset->children.push_back(std::move(*imported));
        }
        asset->layout.spacing = (std::max)(0.0f, asset->layout.spacing);
        asset->layout.flexGrow = (std::max)(0.0f, asset->layout.flexGrow);
        asset->layout.gridColumns = (std::max)(1u, asset->layout.gridColumns);
        asset->style.opacity = (std::clamp)(asset->style.opacity, 0.0f, 1.0f);
        return asset;
    }

    bool ApplyAttribute(UIElement& element,
        const NxmlTypeDescriptor* descriptor, const NxmlAttribute& attribute)
    {
        const auto name = attribute.name;
        if (name == "style")
        {
            const auto* text = std::get_if<std::string>(&attribute.value);
            if (!text)
                return false;
            auto rule = NSSParser::ParseInline(*text);
            if (!rule)
                return false;
            element.SetInlineStyleRule(std::make_shared<UIStyleRule>(std::move(*rule)));
            return true;
        }
        if (name == "slot" || name == "slot-name")
            return true;
        if (name == "text")
        {
            if (const auto* text = std::get_if<std::string>(&attribute.value))
                element.SetText(*text);
            return true;
        }
        if (name == "enabled")
        {
            if (const auto* value = std::get_if<bool>(&attribute.value))
                element.SetEnabled(*value);
            return true;
        }
        if (name == "visible")
        {
            if (const auto* value = std::get_if<bool>(&attribute.value))
                element.SetVisible(*value);
            return true;
        }
        if (name == "focusable")
        {
            if (const auto* value = std::get_if<bool>(&attribute.value))
                element.SetFocusable(*value);
            return true;
        }
        if (name == "picking-mode")
        {
            if (const auto* value = std::get_if<std::string>(&attribute.value))
                element.SetPickingMode(*value == "Ignore" ? UIPickingMode::Ignore : UIPickingMode::Position);
            return true;
        }
        if (name == "tooltip")
        {
            if (const auto* value = std::get_if<std::string>(&attribute.value))
                element.SetTooltip(*value);
            return true;
        }
        if (name == "binding-path" || name == "tabindex")
            return true;
        if (name.rfind("layout-", 0u) == 0u || name.rfind("style-", 0u) == 0u ||
            name.rfind("nine-slice-", 0u) == 0u || name.rfind("texture-", 0u) == 0u ||
            name.rfind("font-", 0u) == 0u)
        {
            // Style/layout aliases are migrated separately to NSS; accepting
            // them keeps the first typed slice compatible with authored
            // documents while NSS takes over.
            return true;
        }

        const auto* text = std::get_if<std::string>(&attribute.value);
        if (text == nullptr)
            return false;
        return descriptor != nullptr && NxmlTypeRegistry::SetAttribute(element, *descriptor, name, *text);
    }

    std::unique_ptr<UIElement> InstantiateNode(const VisualElementAsset& asset, bool& hasInlineStyles)
    {
        const auto type = asset.xmlType == "TemplateContainer" ? UIElementType::TemplateContainer : ElementTypeFromNxml(asset.xmlType);
        std::unique_ptr<UIElement> element;
        if (const auto* descriptor = NxmlTypeRegistry::Find(asset.xmlType))
            element = NxmlTypeRegistry::Create(*descriptor, asset.name, asset.nodeGuid);
        if (!element)
            element = CreateDocumentElement(type, asset.name, asset.nodeGuid);
        if (!element)
            return nullptr;
        if (!asset.bindingPath.empty())
            element->SetBindingPath(asset.bindingPath);
        for (const auto& className : asset.classes)
            element->AddClass(className);
        if (asset.focusableSpecified)
            element->SetFocusable(asset.focusable);
        if (asset.tabIndexSpecified)
            element->SetTabIndex(asset.tabIndex);
        if (asset.pickingModeSpecified)
            element->SetPickingMode(static_cast<UIPickingMode>(asset.pickingMode));
        if (!asset.tooltip.empty())
            element->SetTooltip(asset.tooltip);
        if (!asset.text.empty() || std::find(asset.authoredAttributes.begin(), asset.authoredAttributes.end(), "text") != asset.authoredAttributes.end())
            element->SetText(asset.text);
        if (asset.hasLayout)
            element->SetLayout(asset.layout);
        if (asset.hasStyle)
            element->SetStyle(asset.style);
        if (auto* image = dynamic_cast<Image*>(element.get()); image && (asset.hasNineSlice || asset.textureId != 0u))
        {
            auto options = image->GetOptions();
            if (asset.hasNineSlice)
                options.nineSlice = asset.nineSlice;
            options.textureId = asset.textureId;
            options.textureGeneration = asset.textureGeneration;
            (void)image->Synchronize(options);
        }
        if (!asset.templateSource.empty())
        {
            if (auto* container = dynamic_cast<TemplateContainer*>(element.get()))
                container->SetTemplatePath(asset.templateSource);
        }
        if (!asset.font.IsNull() || asset.fontAssetId != 0u || asset.fontPixelSize != 16u)
            element->SetFont(asset.fontAssetId, static_cast<uint16_t>(asset.fontPixelSize));
        if (asset.passwordModeSpecified)
        {
            if (auto* field = dynamic_cast<TextField*>(element.get()))
            {
                auto options = field->GetOptions();
                options.masked = asset.passwordMode;
                field->Synchronize(field->GetText(), options);
            }
        }
        const auto* descriptor = NxmlTypeRegistry::Find(asset.xmlType);
        for (const auto& attribute : asset.attributes)
            if (!ApplyAttribute(*element, descriptor, attribute))
                return nullptr;

        // Range setters can clamp the current value. Apply the authored value after all bounds.
        if (asset.value)
            element->SetValue(static_cast<float>(*asset.value));
        if (asset.checked)
            element->SetChecked(*asset.checked);
        if (asset.selected)
        {
            if (auto* dropdown = dynamic_cast<Dropdown*>(element.get()))
                dropdown->SetDropdownSelected(*asset.selected);
            else
                element->SetSelected(*asset.selected > 0);
        }
        for (const auto& child : asset.children)
        {
            auto childElement = InstantiateNode(*child, hasInlineStyles);
            if (!childElement)
                return nullptr;
            element->AddChild(std::move(childElement));
        }
        hasInlineStyles |= static_cast<bool>(element->GetInlineStyleRule());
        return element;
    }
}

std::optional<VisualTreeAsset> NxmlImporter::Import(
    const std::string_view text, std::vector<NxmlImportDiagnostic>* diagnostics)
{
    std::vector<XmlDiagnostic> xmlDiagnostics;
    auto xml = XmlSyntaxTree::Parse(text, &xmlDiagnostics);
    for (const auto& diagnostic : xmlDiagnostics)
        if (diagnostics != nullptr)
            diagnostics->push_back({ "$.xml:" + std::to_string(diagnostic.line) + ":" +
                std::to_string(diagnostic.column), diagnostic.message, true });
    if (!xml.has_value() || xml->GetRoot() == nullptr)
        return std::nullopt;

    if (!ResolveTemplateNames(*xml->GetRoot(), diagnostics))
        return std::nullopt;
    const auto& documentRoot = *xml->GetRoot();
    if (documentRoot.kind != XmlNode::Kind::Element)
        return std::nullopt;
    VisualTreeAsset asset;
    for (const auto& instruction : xml->GetProcessingInstructions())
    {
        if (instruction.target != "visual-tree-asset")
            continue;
        for (const auto& attribute : instruction.attributes)
        {
            if (attribute.name == "version")
            {
                const auto& text = attribute.value;
                uint32_t version = 0;
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), version);
                if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size() ||
                    version != VisualTreeAsset::CurrentVersion)
                {
                    if (diagnostics)
                        diagnostics->push_back({"$.version", "unsupported visual tree asset version", true});
                    return std::nullopt;
                }
                asset.SetVersion(version);
            }
            if (attribute.name == "document-id")
            {
                const auto id = Guid::TryParse(attribute.value);
                if (id)
                    asset.SetDocumentId(*id);
            }
        }
    }

    std::unique_ptr<VisualElementAsset> root;
    if (LocalName(documentRoot.name) == "NXML")
    {
        const auto* xmlNamespace = documentRoot.FindAttribute("xmlns:ui");
        if (!xmlNamespace || *xmlNamespace != kNxmlNamespace)
        {
            if (diagnostics)
                diagnostics->push_back({"$.root", "NXML document must declare xmlns:ui as nullus:ui", true});
            return std::nullopt;
        }
        std::vector<const XmlNode*> roots;
        for (const auto& child : documentRoot.children)
        {
            const auto tag = LocalName(child.name);
            // The writer emits a source-only template dependency alongside the authored root.
            const bool declaration = tag == "template" && !child.HasAttribute("node-guid") && child.children.empty();
            if (child.kind == XmlNode::Kind::Element && tag != "style" && tag != "dependency" && !declaration)
                roots.push_back(&child);
        }
        if (roots.empty())
        {
            if (diagnostics)
                diagnostics->push_back({"$.root", "NXML document must contain a root element", true});
            return std::nullopt;
        }
        if (roots.size() == 1u)
        {
            auto single = ImportNode(*roots.front(), "$.root", diagnostics);
            if (!single)
                return std::nullopt;
            root = std::move(*single);
        }
        else
        {
            root = std::make_unique<VisualElementAsset>();
            root->xmlType = "VisualElement";
            root->type = UIElementType::Panel;
            root->name = "Root";
            root->nodeGuid = Guid::NewDeterministic("nxml-node:$.root");
            for (const auto* child : roots)
            {
                auto imported = ImportNode(*child, "$.root.children[" +
                    std::to_string(root->children.size()) + "]", diagnostics);
                if (!imported)
                    return std::nullopt;
                root->children.push_back(std::move(*imported));
            }
        }
    }
    else
    {
        auto single = ImportNode(documentRoot, "$.root", diagnostics);
        if (!single)
            return std::nullopt;
        root = std::move(*single);
    }

    std::unordered_set<Guid> guids;
    const auto validateIds = [&](auto&& self, const VisualElementAsset& node, const std::string& path) -> bool
    {
        if (node.nodeGuid.IsValid() && !guids.insert(node.nodeGuid).second)
        {
            if (diagnostics)
                diagnostics->push_back({path + ".nodeGuid", "duplicate node GUID", true});
            return false;
        }
        for (size_t index = 0; index < node.children.size(); ++index)
            if (!self(self, *node.children[index], path + ".children[" + std::to_string(index) + "]"))
                return false;
        return true;
    };
    if (!validateIds(validateIds, *root, "$.root"))
        return std::nullopt;

    asset.SetRoot(std::move(root));
    std::vector<std::string> dependencies;
    std::vector<std::string> styles;
    std::vector<std::string> templates;
    CollectMetadata(documentRoot, dependencies, styles, templates);
    asset.SetDependencies(std::move(dependencies));
    asset.SetStyleSheets(std::move(styles));
    asset.SetTemplates(std::move(templates));
    return asset;
}

std::unique_ptr<UIElement> VisualTreeAsset::Instantiate() const
{
    if (m_root == nullptr)
        return nullptr;
    bool hasInlineStyles = false;
    auto root = InstantiateNode(*m_root, hasInlineStyles);
    if (root && hasInlineStyles)
        UIStyleSheet::FromRules({}).Apply(*root);
    return root;
}

namespace
{
    std::unique_ptr<VisualElementAsset> CloneAssetNode(const VisualElementAsset& node)
    {
        auto copy = std::make_unique<VisualElementAsset>();
        copy->xmlType = node.xmlType;
        copy->type = node.type;
        copy->text = node.text;
        copy->name = node.name;
        copy->classes = node.classes;
        copy->nodeGuid = node.nodeGuid;
        copy->layout = node.layout;
        copy->style = node.style;
        copy->hasLayout = node.hasLayout;
        copy->hasStyle = node.hasStyle;
        copy->passwordMode = node.passwordMode;
        copy->passwordModeSpecified = node.passwordModeSpecified;
        copy->focusable = node.focusable;
        copy->focusableSpecified = node.focusableSpecified;
        copy->pickingMode = node.pickingMode;
        copy->pickingModeSpecified = node.pickingModeSpecified;
        copy->tooltip = node.tooltip;
        copy->tabIndex = node.tabIndex;
        copy->tabIndexSpecified = node.tabIndexSpecified;
        copy->bindingPath = node.bindingPath;
        copy->requiresRenderTarget = node.requiresRenderTarget;
        copy->value = node.value;
        copy->checked = node.checked;
        copy->selected = node.selected;
        copy->textureId = node.textureId;
        copy->textureGeneration = node.textureGeneration;
        copy->fontAssetId = node.fontAssetId;
        copy->fontPixelSize = node.fontPixelSize;
        copy->texture = node.texture;
        copy->font = node.font;
        copy->nineSlice = node.nineSlice;
        copy->hasNineSlice = node.hasNineSlice;
        copy->attributes = node.attributes;
        copy->authoredAttributes = node.authoredAttributes;
        copy->templateSource = node.templateSource;
        copy->templateExpanded = node.templateExpanded;
        copy->templateOverrides = node.templateOverrides;
        copy->children.reserve(node.children.size());
        for (const auto& child : node.children)
            copy->children.push_back(CloneAssetNode(*child));
        return copy;
    }
}

std::unique_ptr<VisualTreeAsset> VisualTreeAsset::Clone() const
{
    auto copy = std::make_unique<VisualTreeAsset>();
    copy->m_version = m_version;
    copy->m_documentId = m_documentId;
    copy->m_dependencies = m_dependencies;
    copy->m_styleSheets = m_styleSheets;
    copy->m_templates = m_templates;
    if (m_root != nullptr)
        copy->m_root = CloneAssetNode(*m_root);
    return copy;
}

std::unique_ptr<VisualElementAsset> VisualTreeAsset::CloneTree(const VisualElementAsset& node)
{
    return CloneAssetNode(node);
}

namespace
{
    std::string AttributeText(const NxmlAttributeValue& value)
    {
        if (const auto* text = std::get_if<std::string>(&value)) return *text;
        if (const auto* boolean = std::get_if<bool>(&value)) return *boolean ? "true" : "false";
        if (const auto* integer = std::get_if<int64_t>(&value)) return std::to_string(*integer);
        if (const auto* unsignedInteger = std::get_if<uint64_t>(&value)) return std::to_string(*unsignedInteger);
        if (const auto* real = std::get_if<double>(&value))
        {
            char buffer[64];
            const auto result = std::to_chars(buffer, buffer + sizeof(buffer), *real);
            return std::string(buffer, result.ptr);
        }
        return {};
    }

    std::string SlotAttribute(const VisualElementAsset& node, std::string_view key)
    {
        for (const auto& attribute : node.attributes)
            if (attribute.name == key)
                return AttributeText(attribute.value);
        return {};
    }

    bool ApplyTemplateOverrides(VisualElementAsset& root, const VisualElementAsset& instance)
    {
        for (const auto& attribute : instance.templateOverrides)
        {
            if (attribute.name != "node-guid" && attribute.name != "slot" && !ApplyAssetAttribute(root, attribute.name, AttributeText(attribute.value), {}, nullptr))
                return false;
        }
        if (!instance.name.empty())
            root.name = instance.name;
        if (!instance.texture.IsNull())
            root.texture = instance.texture;
        if (!instance.font.IsNull())
            root.font = instance.font;
        if (instance.hasNineSlice)
        {
            root.nineSlice = instance.nineSlice;
            root.hasNineSlice = true;
        }
        return true;
    }
}

bool VisualTreeAsset::ExpandTemplates(const TemplateResolver& resolver, std::string* error)
{
    if (m_root == nullptr)
        return true;
    const std::function<std::unique_ptr<VisualElementAsset>(const VisualElementAsset&, uint32_t)> expand =
        [&expand, &resolver, error](const VisualElementAsset& node, const uint32_t depth) -> std::unique_ptr<VisualElementAsset>
        {
            if (node.templateExpanded)
                return CloneAssetNode(node);
            if (depth > 64u)
            {
                if (error) *error = "template depth exceeded";
                return nullptr;
            }
            if (!node.templateSource.empty())
            {
                auto resolved = resolver ? resolver(node.templateSource) : nullptr;
                if (!resolved || resolved->GetRoot() == nullptr)
                {
                    if (error) *error = "template not found: " + node.templateSource;
                    return nullptr;
                }
                auto container = std::make_unique<VisualElementAsset>();
                container->xmlType = node.xmlType;
                container->type = node.type;
                container->nodeGuid = node.nodeGuid;
                container->templateSource = node.templateSource;
                container->templateExpanded = true;
                container->templateOverrides = node.templateOverrides;
                auto root = expand(*resolved->GetRoot(), depth + 1u);
                if (!root)
                    return nullptr;
                // The authored instance name identifies the expanded root;
                // keeping it on this structural wrapper creates duplicate name lookups.
                if (!ApplyTemplateOverrides(*root, node))
                {
                    if (error) *error = "invalid attributes on template: " + node.templateSource;
                    return nullptr;
                }
                const auto scope = node.nodeGuid.ToString();
                const auto scopeIds = [&scope](auto&& self, VisualElementAsset& child) -> void
                {
                    child.nodeGuid = Guid::NewDeterministic(scope + ":" + child.nodeGuid.ToString());
                    for (auto& nested : child.children)
                        self(self, *nested);
                };
                scopeIds(scopeIds, *root);
                std::unordered_map<std::string, VisualElementAsset*> slots;
                const auto collectSlots = [&](const auto& self, VisualElementAsset& target) -> bool
                {
                    if (target.templateExpanded)
                        return true;
                    const auto name = SlotAttribute(target, "slot-name");
                    if (!name.empty() && !slots.emplace(name, &target).second)
                    {
                        if (error)
                            *error = "duplicate slot '" + name + "' in " + node.templateSource;
                        return false;
                    }
                    for (auto& child : target.children)
                        if (!self(self, *child))
                            return false;
                    return true;
                };
                if (!collectSlots(collectSlots, *root))
                    return nullptr;
                container->children.push_back(std::move(root));
                for (const auto& child : node.children)
                {
                    auto expandedChild = expand(*child, depth + 1u);
                    if (!expandedChild) return nullptr;
                    const auto slot = SlotAttribute(*child, "slot");
                    auto* destination = container.get();
                    if (!slot.empty())
                    {
                        const auto found = slots.find(slot);
                        if (found == slots.end())
                        {
                            if (error)
                                *error = "unknown slot '" + slot + "' in " + node.templateSource;
                            return nullptr;
                        }
                        destination = found->second;
                    }
                    destination->children.push_back(std::move(expandedChild));
                }
                return container;
            }
            auto copy = CloneAssetNode(node);
            copy->children.clear();
            for (const auto& child : node.children)
            {
                auto expandedChild = expand(*child, depth + 1u);
                if (!expandedChild) return nullptr;
                copy->children.push_back(std::move(expandedChild));
            }
            return copy;
        };
    auto expanded = expand(*m_root, 0u);
    if (!expanded)
        return false;
    m_root = std::move(expanded);
    return true;
}
}
