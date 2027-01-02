#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

// Inputs are size-limited by the caller. Reject ambiguous duplicate keys,
// excessive nesting and malformed Unicode before using any field.
struct Json {
    enum Type { Object, Array, String, Number, Literal } type = Literal;
    std::map<std::string, Json> fields;
    std::vector<Json> items;
    std::string text;

    static Json parse(const std::string &input);
    const Json &at(const std::string &key) const { return fields.at(key); }
    const std::string &str() const;
    int64_t number(int64_t min, int64_t max) const;
    const std::vector<Json> &array() const;
};
