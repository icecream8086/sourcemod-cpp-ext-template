#include "binding/l4d2/l4d2_gamedata.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace template_ext::binding::l4d2
{
namespace
{

constexpr std::size_t kMaxNestingDepth = 16;
constexpr std::size_t kMaxEntriesPerBlock = 4096;

struct KeyValueNode
{
    std::string key;
    bool has_value = false;
    std::string value;
    std::vector<KeyValueNode> children;
};

[[nodiscard]] bool IsSpace(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

[[nodiscard]] int HexValue(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F')
    {
        return c - 'A' + 10;
    }
    return -1;
}

class TokenParser
{
public:
    explicit TokenParser(std::string_view input) noexcept : input_(input) {}

    [[nodiscard]] Result<KeyValueNode> ParseDocument()
    {
        try
        {
            SkipTrivia();
            if (failed_)
            {
                return Fail(ErrorKind::InvalidArgument, error_);
            }
            if (AtEnd())
            {
                FailWith("empty document");
                return Fail(ErrorKind::InvalidArgument, error_);
            }
            KeyValueNode root;
            if (!ParseEntry(root, 0))
            {
                return Fail(ErrorKind::InvalidArgument, error_);
            }
            SkipTrivia();
            if (failed_)
            {
                return Fail(ErrorKind::InvalidArgument, error_);
            }
            if (!AtEnd())
            {
                FailWith("unexpected trailing content");
                return Fail(ErrorKind::InvalidArgument, error_);
            }
            return root;
        }
        catch (...)
        {
            return Fail(ErrorKind::Internal, "l4d2 gamedata parser threw an exception");
        }
    }

private:
    [[nodiscard]] bool AtEnd() const noexcept { return pos_ >= input_.size(); }

    [[nodiscard]] char Peek() const noexcept
    {
        return AtEnd() ? '\0' : input_.at(pos_);
    }

    void FailWith(std::string detail)
    {
        if (!failed_)
        {
            failed_ = true;
            error_ = "l4d2 gamedata: " + std::move(detail);
        }
    }

    void SkipTrivia()
    {
        while (!failed_ && !AtEnd())
        {
            const char c = input_.at(pos_);
            if (IsSpace(c))
            {
                ++pos_;
                continue;
            }
            if (c == '/' && pos_ + 1u < input_.size() && input_.at(pos_ + 1u) == '/')
            {
                pos_ += 2u;
                while (!AtEnd() && input_.at(pos_) != '\n')
                {
                    ++pos_;
                }
                continue;
            }
            if (c == '/' && pos_ + 1u < input_.size() && input_.at(pos_ + 1u) == '*')
            {
                pos_ += 2u;
                bool closed = false;
                while (pos_ + 1u < input_.size())
                {
                    if (input_.at(pos_) == '*' && input_.at(pos_ + 1u) == '/')
                    {
                        pos_ += 2u;
                        closed = true;
                        break;
                    }
                    ++pos_;
                }
                if (!closed)
                {
                    FailWith("unterminated block comment");
                    return;
                }
                continue;
            }
            break;
        }
    }

    bool ReadQuoted(std::string& out)
    {
        if (AtEnd() || Peek() != '"')
        {
            FailWith("expected quoted string");
            return false;
        }
        ++pos_;
        std::string result;
        while (!AtEnd())
        {
            const char c = input_.at(pos_);
            ++pos_;
            if (c == '"')
            {
                out = std::move(result);
                return true;
            }
            if (c == '\n' || c == '\r')
            {
                FailWith("unterminated quoted string");
                return false;
            }
            if (c != '\\')
            {
                result.push_back(c);
                continue;
            }
            if (AtEnd())
            {
                FailWith("unterminated escape sequence");
                return false;
            }
            const char escaped = input_.at(pos_);
            ++pos_;
            switch (escaped)
            {
            case '"':
                result.push_back('"');
                break;
            case '\\':
                result.push_back('\\');
                break;
            case 'n':
                result.push_back('\n');
                break;
            case 'r':
                result.push_back('\r');
                break;
            case 't':
                result.push_back('\t');
                break;
            case 'x':
            {
                if (pos_ + 1u >= input_.size())
                {
                    FailWith("incomplete hexadecimal escape");
                    return false;
                }
                const int high = HexValue(input_.at(pos_));
                const int low = HexValue(input_.at(pos_ + 1u));
                if (high < 0 || low < 0)
                {
                    FailWith("invalid hexadecimal escape");
                    return false;
                }
                pos_ += 2u;
                const unsigned high_nibble = static_cast<unsigned>(high);
                const unsigned low_nibble = static_cast<unsigned>(low);
                result.push_back(
                    static_cast<char>((high_nibble << 4u) | low_nibble));
                break;
            }
            default:
                FailWith("unsupported escape sequence");
                return false;
            }
        }
        FailWith("unterminated quoted string");
        return false;
    }

    bool ParseBlock(std::vector<KeyValueNode>& out, std::size_t depth)
    {
        std::vector<KeyValueNode> children;
        while (true)
        {
            SkipTrivia();
            if (failed_)
            {
                return false;
            }
            if (AtEnd())
            {
                FailWith("unterminated block");
                return false;
            }
            if (Peek() == '}')
            {
                ++pos_;
                out = std::move(children);
                return true;
            }
            if (children.size() >= kMaxEntriesPerBlock)
            {
                FailWith("too many entries in block");
                return false;
            }
            KeyValueNode child;
            if (!ParseEntry(child, depth))
            {
                return false;
            }
            children.push_back(std::move(child));
        }
    }

    bool ParseEntry(KeyValueNode& node, std::size_t depth)
    {
        if (depth > kMaxNestingDepth)
        {
            FailWith("nesting depth exceeded");
            return false;
        }
        if (AtEnd() || Peek() != '"')
        {
            FailWith("expected quoted key");
            return false;
        }
        if (!ReadQuoted(node.key))
        {
            return false;
        }
        if (node.key.empty())
        {
            FailWith("empty key");
            return false;
        }
        SkipTrivia();
        if (failed_)
        {
            return false;
        }
        if (AtEnd())
        {
            FailWith("unexpected end of document after key");
            return false;
        }
        const char next = Peek();
        if (next == '{')
        {
            ++pos_;
            node.has_value = false;
            return ParseBlock(node.children, depth + 1u);
        }
        if (next == '"')
        {
            if (!ReadQuoted(node.value))
            {
                return false;
            }
            node.has_value = true;
            return true;
        }
        FailWith("expected '{' or quoted value for key '" + node.key + "'");
        return false;
    }

    std::string_view input_;
    std::size_t pos_ = 0;
    bool failed_ = false;
    std::string error_;
};

[[nodiscard]] bool ParseU32Decimal(std::string_view text, std::uint32_t& out) noexcept
{
    if (text.empty() || text.size() > 10u)
    {
        return false;
    }
    std::uint64_t value = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        value = value * 10u + static_cast<std::uint64_t>(c - '0');
        if (value > 0xFFFFFFFFull)
        {
            return false;
        }
    }
    out = static_cast<std::uint32_t>(value);
    return true;
}

[[nodiscard]] bool IsValidLinuxSignature(std::string_view value) noexcept
{
    if (value.size() < 2u || value.front() != '@')
    {
        return false;
    }
    for (std::size_t i = 1; i < value.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(value.at(i));
        if (c <= 0x20u || c >= 0x7fu)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool ContainsName(const std::vector<std::string>& names, std::string_view name)
{
    for (const std::string& entry : names)
    {
        if (entry == name)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] Result<L4D2GamedataSignature> BuildSignature(const KeyValueNode& node)
{
    if (node.has_value)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: signature '" + node.key + "' must be a block");
    }
    L4D2GamedataSignature signature;
    signature.name = node.key;
    bool seen_library = false;
    bool seen_linux = false;
    bool seen_windows = false;
    bool seen_mac = false;
    for (const KeyValueNode& field : node.children)
    {
        if (!field.has_value)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: signature '" + node.key + "' key '" + field.key +
                            "' must have a quoted value");
        }
        if (field.key == "library")
        {
            if (seen_library)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: signature '" + node.key + "' has duplicate library");
            }
            seen_library = true;
            signature.library = field.value;
        }
        else if (field.key == "linux")
        {
            if (seen_linux)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: signature '" + node.key + "' has duplicate linux");
            }
            seen_linux = true;
            signature.linux_signature = field.value;
        }
        else if (field.key == "windows")
        {
            if (seen_windows || field.value.empty())
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: signature '" + node.key + "' has invalid windows entry");
            }
            seen_windows = true;
        }
        else if (field.key == "mac")
        {
            if (seen_mac || field.value.empty())
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: signature '" + node.key + "' has invalid mac entry");
            }
            seen_mac = true;
        }
        else
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: signature '" + node.key + "' has unknown key '" +
                            field.key + "'");
        }
    }
    if (!seen_library || signature.library.empty())
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: signature '" + node.key + "' has no library");
    }
    if (!seen_linux)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: signature '" + node.key + "' has no Linux entry");
    }
    if (!IsValidLinuxSignature(signature.linux_signature))
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: signature '" + node.key + "' has an invalid Linux signature");
    }
    return signature;
}

[[nodiscard]] Result<L4D2GamedataOffset> BuildOffset(const KeyValueNode& node)
{
    if (node.has_value)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: offset '" + node.key + "' must be a block");
    }
    L4D2GamedataOffset offset;
    offset.name = node.key;
    bool seen_linux = false;
    bool seen_windows = false;
    bool seen_mac = false;
    for (const KeyValueNode& field : node.children)
    {
        if (!field.has_value)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: offset '" + node.key + "' key '" + field.key +
                            "' must have a quoted value");
        }
        std::uint32_t value = 0;
        if (!ParseU32Decimal(field.value, value))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: offset '" + node.key + "' has invalid numeric value for '" +
                            field.key + "'");
        }
        if (field.key == "linux")
        {
            if (seen_linux)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: offset '" + node.key + "' has duplicate linux");
            }
            seen_linux = true;
            offset.linux_offset = value;
        }
        else if (field.key == "windows")
        {
            if (seen_windows)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: offset '" + node.key + "' has duplicate windows");
            }
            seen_windows = true;
        }
        else if (field.key == "mac")
        {
            if (seen_mac)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: offset '" + node.key + "' has duplicate mac");
            }
            seen_mac = true;
        }
        else
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: offset '" + node.key + "' has unknown key '" + field.key +
                            "'");
        }
    }
    if (!seen_linux)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: offset '" + node.key + "' has no Linux entry");
    }
    return offset;
}

[[nodiscard]] Result<L4D2Gamedata> BuildGamedata(const KeyValueNode& root)
{
    if (root.key != "Games" || root.has_value)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata: root block must be 'Games'");
    }
    if (root.children.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata: missing game block");
    }
    if (root.children.size() != 1u)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: exactly one game block is supported");
    }
    const KeyValueNode& game = root.children.front();
    if (game.key != kL4D2GamedataGame || game.has_value)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 gamedata: unsupported game '" + game.key + "' (expected 'left4dead2')");
    }
    L4D2Gamedata gamedata;
    gamedata.game = game.key;
    bool seen_signatures = false;
    bool seen_offsets = false;
    for (const KeyValueNode& section : game.children)
    {
        if (section.has_value)
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: section '" + section.key + "' must be a block");
        }
        if (section.key == "Signatures")
        {
            if (seen_signatures)
            {
                return Fail(ErrorKind::InvalidArgument,
                            "l4d2 gamedata: duplicate Signatures section");
            }
            seen_signatures = true;
            if (section.children.empty())
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata: Signatures section is empty");
            }
            std::vector<std::string> names;
            for (const KeyValueNode& entry : section.children)
            {
                if (ContainsName(names, entry.key))
                {
                    return Fail(ErrorKind::InvalidArgument,
                                "l4d2 gamedata: duplicate signature '" + entry.key + "'");
                }
                names.push_back(entry.key);
                auto signature = BuildSignature(entry);
                if (!signature)
                {
                    return Fail(signature.error());
                }
                gamedata.signatures.push_back(std::move(*signature));
            }
        }
        else if (section.key == "Offsets")
        {
            if (seen_offsets)
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata: duplicate Offsets section");
            }
            seen_offsets = true;
            std::vector<std::string> names;
            for (const KeyValueNode& entry : section.children)
            {
                if (ContainsName(names, entry.key))
                {
                    return Fail(ErrorKind::InvalidArgument,
                                "l4d2 gamedata: duplicate offset '" + entry.key + "'");
                }
                names.push_back(entry.key);
                auto offset = BuildOffset(entry);
                if (!offset)
                {
                    return Fail(offset.error());
                }
                gamedata.offsets.push_back(std::move(*offset));
            }
        }
        else
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata: unsupported game section '" + section.key + "'");
        }
    }
    if (!seen_signatures)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata: missing Signatures section");
    }
    return gamedata;
}

} // namespace

Result<L4D2Gamedata> ParseL4D2Gamedata(std::string_view text)
{
    try
    {
        TokenParser parser(text);
        auto root = parser.ParseDocument();
        if (!root)
        {
            return Fail(root.error());
        }
        return BuildGamedata(*root);
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 gamedata parsing threw an exception");
    }
}

Result<L4D2Gamedata> LoadL4D2GamedataFile(const GamedataPath& path)
{
    try
    {
        // GamedataPath is non-empty by construction; keep the defensive raw
        // check for forged values.
        if (path.View().empty())
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 gamedata path is empty");
        }
        std::ifstream stream(std::string(path.View()), std::ios::binary | std::ios::ate);
        if (!stream.is_open())
        {
            return Fail(ErrorKind::Io,
                        "l4d2 gamedata file could not be opened: " + std::string(path.View()));
        }
        const std::streampos end = stream.tellg();
        if (end <= std::streampos(0))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata file size is invalid: " + std::string(path.View()));
        }
        const auto offset = static_cast<std::uint64_t>(static_cast<std::streamoff>(end));
        if (offset > static_cast<std::uint64_t>(kL4D2MaxGamedataBytes))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 gamedata file is too large: " + std::string(path.View()));
        }
        std::string text(static_cast<std::size_t>(offset), '\0');
        stream.seekg(0, std::ios::beg);
        stream.read(text.data(), static_cast<std::streamsize>(offset));
        if (!stream)
        {
            return Fail(ErrorKind::Io,
                        "l4d2 gamedata file could not be read: " + std::string(path.View()));
        }
        return ParseL4D2Gamedata(text);
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 gamedata file load threw an exception");
    }
}

const L4D2GamedataSignature* FindL4D2Signature(const L4D2Gamedata& gamedata,
                                               std::string_view name) noexcept
{
    for (const L4D2GamedataSignature& signature : gamedata.signatures)
    {
        if (signature.name == name)
        {
            return &signature;
        }
    }
    return nullptr;
}

} // namespace template_ext::binding::l4d2
