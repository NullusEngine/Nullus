#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
    struct XmlAttribute
    {
        std::string name;
        std::string value;
    };

    struct NLS_UI_API XmlNode
    {
        enum class Kind : uint8_t
        {
            Element,
            Text
        };

        Kind kind = Kind::Element;
        std::string name;
        std::vector<XmlAttribute> attributes;
        std::vector<XmlNode> children;
        std::string text;
        uint32_t line = 0u;
        uint32_t column = 0u;

        [[nodiscard]] const std::string* FindAttribute(std::string_view attributeName) const;
        [[nodiscard]] bool HasAttribute(std::string_view attributeName) const;
    };

    struct XmlDiagnostic
    {
        uint32_t line = 0u;
        uint32_t column = 0u;
        std::string message;
    };

    struct XmlProcessingInstruction
    {
        std::string target;
        std::vector<XmlAttribute> attributes;
        uint32_t line = 0u;
        uint32_t column = 0u;
    };

    /**
     * @brief XML nodes and processing instructions before NXML control types are resolved.
     * @note Parsing does not resolve schemas, expand external entities or validate DTDs.
     */
    class NLS_UI_API XmlSyntaxTree
    {
    public:
        XmlSyntaxTree() = default;

        static std::optional<XmlSyntaxTree> Parse(
            std::string_view text,
            std::vector<XmlDiagnostic>* diagnostics = nullptr);

        [[nodiscard]] const XmlNode* GetRoot() const { return m_root ? &*m_root : nullptr; }
        [[nodiscard]] XmlNode* GetRoot() { return m_root ? &*m_root : nullptr; }
        [[nodiscard]] const std::vector<XmlProcessingInstruction>& GetProcessingInstructions() const
        {
            return m_processingInstructions;
        }
        void SetRoot(XmlNode root) { m_root = std::move(root); }
        void AddProcessingInstruction(XmlProcessingInstruction instruction)
        {
            m_processingInstructions.push_back(std::move(instruction));
        }

        static std::string Write(const XmlNode& root, int indent = 2,
            const std::vector<XmlProcessingInstruction>* processingInstructions = nullptr);

        static std::string EscapeText(std::string_view text);
        static std::string EscapeAttribute(std::string_view text);

    private:
        std::optional<XmlNode> m_root;
        std::vector<XmlProcessingInstruction> m_processingInstructions;
    };
}
