// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <locale>
#include <sstream>

namespace claude
{

namespace
{

// Deeper nesting than this is an attack or a mistake. The parser recurses, so it must stop somewhere.
constexpr int MaxDepth = 32;

void appendUtf8(std::string& out, unsigned code)
{
    if (code < 0x80)
    {
        out += static_cast<char>(code);
    }
    else if (code < 0x800)
    {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    else if (code < 0x10000)
    {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    else
    {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

// Length of the UTF-8 sequence at pos, 0 if there is none
std::size_t utf8Length(const std::string& s, std::size_t pos)
{
    auto c = static_cast<unsigned char>(s[pos]);
    std::size_t length = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;

    if (length == 0 || pos + length > s.size()) return 0;

    for (std::size_t i = 1; i < length; ++i)
    {
        if ((static_cast<unsigned char>(s[pos + i]) & 0xC0) != 0x80) return 0;
    }

    return length;
}

void writeString(std::string& out, const std::string& s)
{
    char escaped[8];
    out += '"';

    for (std::size_t i = 0; i < s.size();)
    {
        auto c = static_cast<unsigned char>(s[i]);
        auto length = utf8Length(s, i);

        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += s[i++];
        }
        else if (c < 0x20 || length == 0)
        {
            // Names in old maps and paths on Windows can hold bytes that are not UTF-8: read them as Latin-1
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
            out += escaped;
            ++i;
        }
        else
        {
            out.append(s, i, length);
            i += length;
        }
    }

    out += '"';
}

class Parser
{
public:
    explicit Parser(const std::string& text) : _text(text) {}

    Json parseAll()
    {
        auto value = parseValue(0);
        skipSpace();
        if (_pos != _text.size()) fail();
        return value;
    }

private:
    [[noreturn]] void fail() const
    {
        throw std::runtime_error("Invalid JSON at character " + std::to_string(_pos));
    }

    void skipSpace()
    {
        while (_pos < _text.size() && std::string(" \t\r\n").find(_text[_pos]) != std::string::npos) ++_pos;
    }

    bool accept(char c)
    {
        skipSpace();
        if (_pos >= _text.size() || _text[_pos] != c) return false;
        ++_pos;
        return true;
    }

    void expect(char c)
    {
        if (!accept(c)) fail();
    }

    Json parseWord(const std::string& word, Json value)
    {
        if (_text.compare(_pos, word.size(), word) != 0) fail();
        _pos += word.size();
        return value;
    }

    Json parseValue(int depth)
    {
        skipSpace();
        if (depth > MaxDepth || _pos >= _text.size()) fail();

        switch (_text[_pos])
        {
        case '{':
        {
            Json::Object object;
            ++_pos;
            if (accept('}')) return object;
            do
            {
                skipSpace();
                auto key = parseString();
                expect(':');
                object[key] = parseValue(depth + 1);
            } while (accept(','));
            expect('}');
            return object;
        }
        case '[':
        {
            Json::Array array;
            ++_pos;
            if (accept(']')) return array;
            do array.push_back(parseValue(depth + 1)); while (accept(','));
            expect(']');
            return array;
        }
        case '"': return parseString();
        case 't': return parseWord("true", true);
        case 'f': return parseWord("false", false);
        case 'n': return parseWord("null", Json());
        default: return parseNumber();
        }
    }

    Json parseNumber()
    {
        auto end = _text.find_first_not_of("+-.0123456789eE", _pos);
        auto word = _text.substr(_pos, end == std::string::npos ? end : end - _pos);

        // Not strtod: it expects a decimal comma when the user's locale has one
        std::istringstream stream(word);
        stream.imbue(std::locale::classic());
        double value = 0;

        if (word.empty() || !(stream >> value) || stream.peek() != EOF || !std::isfinite(value)) fail();

        _pos += word.size();
        return value;
    }

    unsigned parseHex()
    {
        if (_pos + 4 > _text.size()) fail();
        auto digits = _text.substr(_pos, 4);
        if (digits.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) fail();
        _pos += 4;
        return static_cast<unsigned>(std::strtoul(digits.c_str(), nullptr, 16));
    }

    std::string parseString()
    {
        std::string out;
        if (_pos >= _text.size() || _text[_pos++] != '"') fail();

        while (true)
        {
            if (_pos >= _text.size()) fail();
            char c = _text[_pos++];

            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) fail();

            if (c != '\\')
            {
                out += c;
                continue;
            }

            if (_pos >= _text.size()) fail();

            switch (c = _text[_pos++])
            {
            case '"': case '\\': case '/': out += c; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u':
            {
                auto code = parseHex();

                // Characters above 0xFFFF come as two halves
                if (code >= 0xD800 && code < 0xDC00)
                {
                    if (_text.compare(_pos, 2, "\\u") != 0) fail();
                    _pos += 2;
                    auto low = parseHex();
                    if (low < 0xDC00 || low > 0xDFFF) fail();
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }

                appendUtf8(out, code);
                break;
            }
            default: fail();
            }
        }
    }

    const std::string& _text;
    std::size_t _pos = 0;
};

[[noreturn]] void wrongType(const char* expected)
{
    throw std::runtime_error(std::string("Expected ") + expected);
}

}

Json Json::parse(const std::string& text)
{
    return Parser(text).parseAll();
}

bool Json::asBool() const
{
    if (_type != Type::Bool) wrongType("true or false");
    return _number != 0;
}

double Json::asNumber() const
{
    if (_type != Type::Number) wrongType("a number");
    return _number;
}

const std::string& Json::asString() const
{
    if (_type != Type::String) wrongType("a text");
    return _string;
}

const Json::Array& Json::asArray() const
{
    if (_type != Type::Array) wrongType("a list");
    return _array;
}

const Json::Object& Json::asObject() const
{
    if (_type != Type::Object) wrongType("an object");
    return _object;
}

const Json& Json::operator[](const std::string& key) const
{
    static const Json null;
    auto found = _object.find(key);
    return found != _object.end() ? found->second : null;
}

Json& Json::set(const std::string& key, Json value)
{
    if (isNull()) _type = Type::Object;
    asObject();
    _object[key] = std::move(value);
    return *this;
}

Json& Json::push(Json value)
{
    if (isNull()) _type = Type::Array;
    asArray();
    _array.push_back(std::move(value));
    return *this;
}

std::string Json::toString() const
{
    std::string out;
    write(out);
    return out;
}

void Json::write(std::string& out) const
{
    switch (_type)
    {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += _number != 0 ? "true" : "false"; break;
    case Type::String: writeString(out, _string); break;

    case Type::Number:
    {
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream.precision(9);
        stream << (std::isfinite(_number) ? _number : 0);
        out += stream.str();
        break;
    }

    case Type::Array:
        out += '[';
        for (const auto& value : _array)
        {
            if (&value != &_array.front()) out += ',';
            value.write(out);
        }
        out += ']';
        break;

    case Type::Object:
        out += '{';
        for (auto it = _object.begin(); it != _object.end(); ++it)
        {
            if (it != _object.begin()) out += ',';
            writeString(out, it->first);
            out += ':';
            it->second.write(out);
        }
        out += '}';
        break;
    }
}

}
