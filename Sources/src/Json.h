// JSON 값, 해석, 출력
#pragma once

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace hanseek {

class JsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Json {
public:
    enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

    Json() = default;
    Json(bool v) : type_(Type::kBool), bool_(v) {}
    Json(int v) : type_(Type::kNumber), number_(v) {}
    Json(double v) : type_(Type::kNumber), number_(v) {}
    Json(const char* v) : type_(Type::kString), string_(v) {}
    Json(std::string v) : type_(Type::kString), string_(std::move(v)) {}
    static Json array(std::vector<Json> items = {});
    static Json object(std::vector<std::pair<std::string, Json>> members = {});

    static Json parse(const std::string& text);  // 문법 오류면 JsonError
    std::string dump() const;                    // 한 줄 출력

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::kNull; }
    bool isString() const { return type_ == Type::kString; }
    bool isNumber() const { return type_ == Type::kNumber; }
    bool isObject() const { return type_ == Type::kObject; }
    bool isArray() const { return type_ == Type::kArray; }
    bool asBool() const { return bool_; }
    double asNumber() const { return number_; }
    const std::string& asString() const { return string_; }
    const std::vector<Json>& items() const { return items_; }

    bool has(const std::string& key) const;
    const Json& operator[](const std::string& key) const;  // 없으면 null
    Json& set(const std::string& key, Json value);         // 이어 쓰기용 자신 반환

private:
    Type type_ = Type::kNull;
    bool bool_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> members_;  // 입력 순서 유지
};

}  // namespace hanseek
