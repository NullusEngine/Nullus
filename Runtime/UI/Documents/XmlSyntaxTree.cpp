#include "UI/Documents/XmlSyntaxTree.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>

namespace NLS::UI
{
namespace
{
    constexpr uint32_t kMaximumDepth = 4096u;

    bool IsNameStart(const char character)
    {
        return std::isalpha(static_cast<unsigned char>(character)) != 0 ||
            character == '_' || character == ':';
    }

    bool IsNameCharacter(const char character)
    {
        return std::isalnum(static_cast<unsigned char>(character)) != 0 ||
            character == '_' || character == ':' || character == '-' || character == '.';
    }

    bool IsWhitespace(const char character)
    {
        return character == ' ' || character == '\t' || character == '\r' || character == '\n';
    }

    void AppendUtf8(std::string& output, const uint32_t codepoint)
    {
        if (codepoint <= 0x7Fu)
        {
            output.push_back(static_cast<char>(codepoint));
        }
        else if (codepoint <= 0x7FFu)
        {
            output.push_back(static_cast<char>(0xC0u | (codepoint >> 6u)));
            output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
        else if (codepoint <= 0xFFFFu)
        {
            output.push_back(static_cast<char>(0xE0u | (codepoint >> 12u)));
            output.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
        else
        {
            output.push_back(static_cast<char>(0xF0u | (codepoint >> 18u)));
            output.push_back(static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
            output.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
    }

    class Parser
    {
    public:
        Parser(std::string_view text, std::vector<XmlDiagnostic>* diagnostics)
            : m_text(text)
            , m_diagnostics(diagnostics)
        {
        }

        std::optional<XmlSyntaxTree> Parse()
        {
            XmlSyntaxTree document;
            bool sawRoot = false;
            while (!AtEnd())
            {
                if (StartsWith("<!--"))
                {
                    if (!SkipComment())
                        return std::nullopt;
                    continue;
                }
                if (StartsWith("<!"))
                {
                    if (!SkipDeclaration())
                        return std::nullopt;
                    continue;
                }
                if (StartsWith("<?"))
                {
                    XmlProcessingInstruction instruction;
                    if (!ReadProcessingInstruction(instruction))
                        return std::nullopt;
                    if (instruction.target == "xml")
                        m_declarationAttributes = instruction.attributes;
                    document.AddProcessingInstruction(std::move(instruction));
                    continue;
                }
                if (Peek() == '<')
                {
                    if (sawRoot)
                    {
                        Error("only one root element is allowed");
                        return std::nullopt;
                    }
                    auto root = ParseElement(0u);
                    if (!root)
                        return std::nullopt;
                    document.SetRoot(std::move(*root));
                    sawRoot = true;
                    continue;
                }
                if (!IsWhitespace(Peek()))
                {
                    Error("text outside the root element is not allowed");
                    return std::nullopt;
                }
                Advance();
            }
            if (!sawRoot)
            {
                Error("document has no root element");
                return std::nullopt;
            }
            return document;
        }

    private:
        bool AtEnd() const { return m_position >= m_text.size(); }
        char Peek(const size_t ahead = 0u) const
        {
            const size_t index = m_position + ahead;
            return index < m_text.size() ? m_text[index] : '\0';
        }

        bool StartsWith(std::string_view prefix) const
        {
            return m_text.substr(m_position, prefix.size()) == prefix;
        }

        void Advance(const size_t count = 1u)
        {
            for (size_t index = 0u; index < count && m_position < m_text.size(); ++index)
            {
                if (m_text[m_position] == '\n')
                {
                    ++m_line;
                    m_column = 1u;
                }
                else
                {
                    ++m_column;
                }
                ++m_position;
            }
        }

        void Error(std::string message)
        {
            if (m_diagnostics != nullptr)
                m_diagnostics->push_back({ m_line, m_column, std::move(message) });
        }

        bool SkipTo(std::string_view terminator)
        {
            const size_t found = m_text.find(terminator, m_position);
            if (found == std::string_view::npos)
            {
                Error("unterminated construct");
                return false;
            }
            Advance(found + terminator.size() - m_position);
            return true;
        }

        bool SkipComment()
        {
            Advance(4u);
            return SkipTo("-->");
        }

        bool SkipDeclaration()
        {
            Advance(2u);
            if (StartsWith("--"))
                return SkipComment();
            if (StartsWith("[CDATA["))
            {
                Error("CDATA is only valid inside an element");
                return false;
            }
            // DOCTYPE and any other declaration: skip its internal subset without
            // resolving it. External entities are never fetched.
            uint32_t bracketDepth = 0u;
            while (!AtEnd())
            {
                if (StartsWith("<!--"))
                {
                    if (!SkipComment())
                        return false;
                    continue;
                }
                if (!AtEnd())
                {
                    const char character = Peek();
                    if (character == '[')
                        ++bracketDepth;
                    else if (character == ']' && bracketDepth > 0u)
                        --bracketDepth;
                    else if (character == '>' && bracketDepth == 0u)
                    {
                        Advance();
                        return true;
                    }
                }
                Advance();
            }
            Error("unterminated declaration");
            return false;
        }

        std::string ParseName()
        {
            if (!IsNameStart(Peek()))
            {
                Error("expected an XML name");
                return {};
            }
            const size_t start = m_position;
            Advance();
            while (!AtEnd() && IsNameCharacter(Peek()))
                Advance();
            return std::string(m_text.substr(start, m_position - start));
        }

        std::string DecodeEntities(std::string_view raw)
        {
            std::string decoded;
            decoded.reserve(raw.size());
            for (size_t index = 0u; index < raw.size(); ++index)
            {
                if (raw[index] != '&')
                {
                    decoded.push_back(raw[index]);
                    continue;
                }
                const size_t semicolon = raw.find(';', index + 1u);
                if (semicolon == std::string_view::npos)
                {
                    decoded.push_back(raw[index]);
                    continue;
                }
                const std::string_view entity = raw.substr(index + 1u, semicolon - index - 1u);
                if (entity == "amp")
                    decoded.push_back('&');
                else if (entity == "lt")
                    decoded.push_back('<');
                else if (entity == "gt")
                    decoded.push_back('>');
                else if (entity == "quot")
                    decoded.push_back('"');
                else if (entity == "apos")
                    decoded.push_back('\'');
                else if (!entity.empty() && entity.front() == '#')
                {
                    uint32_t value = 0u;
                    const bool hexadecimal = entity.size() > 1u && (entity[1] == 'x' || entity[1] == 'X');
                    const std::string_view digits = entity.substr(1u + (hexadecimal ? 1u : 0u));
                    const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), value,
                        hexadecimal ? 16 : 10);
                    const bool validCodepoint = value == 0x9u || value == 0xAu || value == 0xDu ||
                        (value >= 0x20u && value <= 0xD7FFu) ||
                        (value >= 0xE000u && value <= 0xFFFDu) ||
                        (value >= 0x10000u && value <= 0x10FFFFu);
                    if (result.ec != std::errc() || result.ptr != digits.data() + digits.size() || !validCodepoint)
                    {
                        Error("invalid numeric entity");
                        return {};
                    }
                    AppendUtf8(decoded, value);
                }
                else
                {
                    Error("unknown entity &" + std::string(entity) + ";");
                    return {};
                }
                index = semicolon;
            }
            return decoded;
        }

        bool ReadAttributeValue(std::string& output)
        {
            if (Peek() != '"' && Peek() != '\'')
            {
                Error("attribute value must be quoted");
                return false;
            }
            const char quote = Peek();
            Advance();
            const size_t start = m_position;
            while (!AtEnd() && Peek() != quote)
            {
                if (Peek() == '<')
                {
                    Error("'<' is not allowed in an attribute value");
                    return false;
                }
                Advance();
            }
            if (AtEnd())
            {
                Error("unterminated attribute value");
                return false;
            }
            output = DecodeEntities(m_text.substr(start, m_position - start));
            Advance();
            return true;
        }

        bool ParseAttributes(std::vector<XmlAttribute>& attributes)
        {
            while (true)
            {
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                if (AtEnd())
                {
                    Error("unterminated start tag");
                    return false;
                }
                if (Peek() == '>' || Peek() == '/')
                    return true;
                std::string name = ParseName();
                if (name.empty())
                    return false;
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                if (Peek() != '=')
                {
                    Error("expected '=' after attribute name");
                    return false;
                }
                Advance();
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                std::string value;
                if (!ReadAttributeValue(value))
                    return false;
                for (const auto& existing : attributes)
                {
                    if (existing.name == name)
                    {
                        Error("duplicate attribute " + name);
                        return false;
                    }
                }
                attributes.push_back({ std::move(name), std::move(value) });
            }
        }

        bool ReadProcessingInstruction(XmlProcessingInstruction& instruction)
        {
            instruction.line = m_line;
            instruction.column = m_column;
            Advance(2u);
            instruction.target = ParseName();
            if (instruction.target.empty())
                return false;
            while (!AtEnd())
            {
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                if (StartsWith("?>"))
                {
                    Advance(2u);
                    return true;
                }
                std::string name = ParseName();
                if (name.empty())
                    return false;
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                if (Peek() != '=')
                {
                    Error("expected '=' after processing-instruction attribute");
                    return false;
                }
                Advance();
                while (!AtEnd() && IsWhitespace(Peek()))
                    Advance();
                std::string value;
                if (!ReadAttributeValue(value))
                    return false;
                for (const auto& existing : instruction.attributes)
                {
                    if (existing.name == name)
                    {
                        Error("duplicate processing-instruction attribute " + name);
                        return false;
                    }
                }
                instruction.attributes.push_back({ std::move(name), std::move(value) });
            }
            Error("unterminated processing instruction");
            return false;
        }

        std::optional<XmlNode> ParseElement(const uint32_t depth)
        {
            if (depth > kMaximumDepth)
            {
                Error("maximum XML depth exceeded");
                return std::nullopt;
            }
            XmlNode node;
            node.kind = XmlNode::Kind::Element;
            node.line = m_line;
            node.column = m_column;
            Advance(); // '<'
            node.name = ParseName();
            if (node.name.empty())
                return std::nullopt;
            if (!ParseAttributes(node.attributes))
                return std::nullopt;

            if (StartsWith("/>"))
            {
                Advance(2u);
                return node;
            }
            if (Peek() != '>')
            {
                Error("expected '>' to close start tag");
                return std::nullopt;
            }
            Advance();

            while (!AtEnd())
            {
                if (StartsWith("</"))
                {
                    Advance(2u);
                    std::string closing = ParseName();
                    if (closing != node.name)
                    {
                        Error("closing tag </" + closing + "> does not match <" + node.name + ">");
                        return std::nullopt;
                    }
                    while (!AtEnd() && IsWhitespace(Peek()))
                        Advance();
                    if (Peek() != '>')
                    {
                        Error("expected '>' in closing tag");
                        return std::nullopt;
                    }
                    Advance();
                    return node;
                }
                if (StartsWith("<!--"))
                {
                    if (!SkipComment())
                        return std::nullopt;
                    continue;
                }
                if (StartsWith("<![CDATA["))
                {
                    Advance(9u);
                    const size_t end = m_text.find("]]>", m_position);
                    if (end == std::string_view::npos)
                    {
                        Error("unterminated CDATA section");
                        return std::nullopt;
                    }
                    XmlNode text;
                    text.kind = XmlNode::Kind::Text;
                    text.line = m_line;
                    text.column = m_column;
                    text.text = std::string(m_text.substr(m_position, end - m_position));
                    node.children.push_back(std::move(text));
                    Advance(end + 3u - m_position);
                    continue;
                }
                if (StartsWith("<?"))
                {
                    XmlProcessingInstruction ignored;
                    if (!ReadProcessingInstruction(ignored))
                        return std::nullopt;
                    continue;
                }
                if (Peek() == '<')
                {
                    auto child = ParseElement(depth + 1u);
                    if (!child)
                        return std::nullopt;
                    node.children.push_back(std::move(*child));
                    continue;
                }
                // Text content. Preserve it verbatim; the document mapper decides
                // whether whitespace is significant for this element.
                XmlNode text;
                text.kind = XmlNode::Kind::Text;
                text.line = m_line;
                text.column = m_column;
                const size_t start = m_position;
                while (!AtEnd() && Peek() != '<')
                    Advance();
                text.text = DecodeEntities(m_text.substr(start, m_position - start));
                const bool whitespaceOnly = std::all_of(text.text.begin(), text.text.end(),
                    [](char character) { return IsWhitespace(character); });
                if (!text.text.empty() && !whitespaceOnly)
                {
                    if (!node.children.empty() && node.children.back().kind == XmlNode::Kind::Text)
                        node.children.back().text += text.text;
                    else
                        node.children.push_back(std::move(text));
                }
            }
            Error("unterminated element <" + node.name + ">");
            return std::nullopt;
        }

        std::string_view m_text;
        std::vector<XmlDiagnostic>* m_diagnostics = nullptr;
        size_t m_position = 0u;
        uint32_t m_line = 1u;
        uint32_t m_column = 1u;
        std::vector<XmlAttribute> m_declarationAttributes;
    };
}

const std::string* XmlNode::FindAttribute(const std::string_view attributeName) const
{
    for (const auto& attribute : attributes)
        if (attribute.name == attributeName)
            return &attribute.value;
    return nullptr;
}

bool XmlNode::HasAttribute(const std::string_view attributeName) const
{
    return FindAttribute(attributeName) != nullptr;
}

std::optional<XmlSyntaxTree> XmlSyntaxTree::Parse(
    const std::string_view text, std::vector<XmlDiagnostic>* diagnostics)
{
    Parser parser(text, diagnostics);
    return parser.Parse();
}

std::string XmlSyntaxTree::EscapeText(std::string_view text)
{
    std::string escaped;
    escaped.reserve(text.size());
    for (const char character : text)
    {
        switch (character)
        {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

std::string XmlSyntaxTree::EscapeAttribute(std::string_view text)
{
    std::string escaped;
    escaped.reserve(text.size());
    for (const char character : text)
    {
        switch (character)
        {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        case '"': escaped += "&quot;"; break;
        case '\'': escaped += "&apos;"; break;
        case '\n': escaped += "&#10;"; break;
        case '\r': escaped += "&#13;"; break;
        case '\t': escaped += "&#9;"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

namespace
{
    void WriteNode(const XmlNode& node, std::ostringstream& output, const int indent, const uint32_t depth)
    {
        const std::string padding(static_cast<size_t>(std::max(0, indent)) * depth, ' ');
        if (node.kind == XmlNode::Kind::Text)
        {
            output << padding << XmlSyntaxTree::EscapeText(node.text) << '\n';
            return;
        }
        output << padding << '<' << node.name;
        for (const auto& attribute : node.attributes)
            output << ' ' << attribute.name << "=\""
                   << XmlSyntaxTree::EscapeAttribute(attribute.value) << '"';
        if (node.children.empty())
        {
            output << "/>\n";
            return;
        }
        const bool textOnly = node.children.size() == 1u && node.children.front().kind == XmlNode::Kind::Text;
        if (textOnly)
        {
            output << '>' << XmlSyntaxTree::EscapeText(node.children.front().text)
                   << "</" << node.name << ">\n";
            return;
        }
        output << ">\n";
        for (const auto& child : node.children)
            WriteNode(child, output, indent, depth + 1u);
        output << padding << "</" << node.name << ">\n";
    }
}

std::string XmlSyntaxTree::Write(const XmlNode& root, const int indent,
                                 const std::vector<XmlProcessingInstruction>* processingInstructions)
{
    std::ostringstream output;
    output << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
    if (processingInstructions != nullptr)
    {
        for (const auto& instruction : *processingInstructions)
        {
            if (instruction.target == "xml")
                continue;
            output << "<?" << instruction.target;
            for (const auto& attribute : instruction.attributes)
                output << ' ' << attribute.name << "=\""
                    << EscapeAttribute(attribute.value) << '"';
            output << "?>\n";
        }
    }
    WriteNode(root, output, indent, 0u);
    return output.str();
}
}
