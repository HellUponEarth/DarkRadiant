// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace claude
{

// A JSON value. Holds just what the connection needs: there is no JSON library in this source tree.
class Json
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() = default;
    Json(bool value) : _type(Type::Bool), _number(value ? 1 : 0) {}
    Json(double value) : _type(Type::Number), _number(value) {}
    Json(int value) : Json(static_cast<double>(value)) {}
    Json(std::size_t value) : Json(static_cast<double>(value)) {}
    Json(const char* value) : _type(Type::String), _string(value) {}
    Json(std::string value) : _type(Type::String), _string(std::move(value)) {}
    Json(Array value) : _type(Type::Array), _array(std::move(value)) {}
    Json(Object value) : _type(Type::Object), _object(std::move(value)) {}

    // Throws std::runtime_error when the text is not exactly one JSON value
    static Json parse(const std::string& text);

    // One line of text, without line breaks. Always valid UTF-8.
    std::string toString() const;

    Type type() const { return _type; }
    bool isNull() const { return _type == Type::Null; }

    // These throw std::runtime_error when the value has another type
    bool asBool() const;
    double asNumber() const;
    const std::string& asString() const;
    const Array& asArray() const;
    const Object& asObject() const;

    // Object member. Null when it is missing.
    const Json& operator[](const std::string& key) const;

    // Object member or array element to write to. A null value turns into the container.
    Json& set(const std::string& key, Json value);
    Json& push(Json value);

private:
    void write(std::string& out) const;

    Type _type = Type::Null;
    double _number = 0;
    std::string _string;
    Array _array;
    Object _object;
};

}
