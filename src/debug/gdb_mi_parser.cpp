#include "gdb_mi_parser.hpp"

#include <cctype>
#include <cstddef>
#include <utility>

namespace crystal::ide::detail {

namespace {

class Parser final {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    [[nodiscard]] std::optional<MiValue> parse() {
        MiValue value = parse_value();
        skip_spaces();
        if (!valid_ || !at_end()) {
            return std::nullopt;
        }
        return value;
    }

private:
    static constexpr std::size_t max_nesting_depth = 128;

    [[nodiscard]] bool at_end() const noexcept { return position_ >= input_.size(); }

    [[nodiscard]] char peek() const noexcept {
        return at_end() ? '\0' : input_[position_];
    }

    void skip_spaces() noexcept {
        while (!at_end() && std::isspace(static_cast<unsigned char>(input_[position_])) != 0) {
            ++position_;
        }
    }

    [[nodiscard]] MiValue parse_value() {
        skip_spaces();
        if (at_end()) {
            valid_ = false;
            return {};
        }
        if (peek() == '{') {
            return parse_tuple();
        }
        if (peek() == '[') {
            return parse_list();
        }
        if (peek() == '"') {
            MiValue value;
            value.kind = MiValue::Kind::string;
            value.text = parse_string();
            return value;
        }
        if (peek() == ',' || peek() == '}' || peek() == ']') {
            valid_ = false;
            return {};
        }
        MiValue value;
        value.kind = MiValue::Kind::opaque;
        const std::size_t start = position_;
        while (!at_end()) {
            const char current = peek();
            if (current == ',' || current == '}' || current == ']') {
                break;
            }
            ++position_;
        }
        value.text = std::string(input_.substr(start, position_ - start));
        while (!value.text.empty()
               && std::isspace(static_cast<unsigned char>(value.text.back())) != 0) {
            value.text.pop_back();
        }
        return value;
    }

    [[nodiscard]] MiValue parse_tuple() {
        MiValue value;
        value.kind = MiValue::Kind::tuple;
        if (depth_ >= max_nesting_depth) {
            valid_ = false;
            return value;
        }
        ++depth_;
        ++position_;
        skip_spaces();
        while (!at_end() && peek() != '}') {
            const std::size_t key_start = position_;
            while (!at_end() && peek() != '=' && peek() != '}'
                   && peek() != ',') {
                ++position_;
            }
            std::string key(input_.substr(key_start, position_ - key_start));
            while (!key.empty()
                   && std::isspace(static_cast<unsigned char>(key.front())) != 0) {
                key.erase(key.begin());
            }
            while (!key.empty()
                   && std::isspace(static_cast<unsigned char>(key.back())) != 0) {
                key.pop_back();
            }
            if (key.empty() || at_end() || peek() != '=') {
                valid_ = false;
                --depth_;
                return value;
            }
            ++position_;
            const std::size_t value_start = position_;
            MiValue item = parse_value();
            if (!valid_ || position_ == value_start) {
                valid_ = false;
                --depth_;
                return value;
            }
            value.fields.insert_or_assign(std::move(key), std::move(item));
            skip_spaces();
            if (peek() == ',') {
                ++position_;
                skip_spaces();
                if (peek() == '}') {
                    valid_ = false;
                    --depth_;
                    return value;
                }
            } else if (peek() != '}') {
                valid_ = false;
                --depth_;
                return value;
            }
        }
        if (peek() != '}') {
            valid_ = false;
            --depth_;
            return value;
        }
        ++position_;
        --depth_;
        return value;
    }

    [[nodiscard]] MiValue parse_list() {
        MiValue value;
        value.kind = MiValue::Kind::list;
        if (depth_ >= max_nesting_depth) {
            valid_ = false;
            return value;
        }
        ++depth_;
        ++position_;
        skip_spaces();
        while (!at_end() && peek() != ']') {
            const std::size_t before = position_;
            MiValue item = parse_list_item();
            if (!valid_ || position_ == before) {
                valid_ = false;
                --depth_;
                return value;
            }
            value.items.push_back(std::move(item));
            skip_spaces();
            if (peek() == ',') {
                ++position_;
                skip_spaces();
                if (peek() == ']') {
                    valid_ = false;
                    --depth_;
                    return value;
                }
            } else if (peek() != ']') {
                valid_ = false;
                --depth_;
                return value;
            }
        }
        if (peek() != ']') {
            valid_ = false;
            --depth_;
            return value;
        }
        ++position_;
        --depth_;
        return value;
    }

    [[nodiscard]] MiValue parse_list_item() {
        skip_spaces();
        const std::size_t start = position_;
        if (!at_end()
            && (std::isalpha(static_cast<unsigned char>(peek())) != 0
                || peek() == '_')) {
            ++position_;
            while (!at_end()
                   && (std::isalnum(static_cast<unsigned char>(peek())) != 0
                       || peek() == '_' || peek() == '-')) {
                ++position_;
            }
            while (!at_end()
                   && std::isspace(static_cast<unsigned char>(peek())) != 0) {
                ++position_;
            }
            if (!at_end() && peek() == '=') {
                ++position_;
                return parse_value();
            }
        }
        position_ = start;
        return parse_value();
    }

    [[nodiscard]] std::string parse_string() {
        std::string result;
        ++position_;
        while (!at_end()) {
            const char current = input_[position_++];
            if (current == '"') {
                return result;
            }
            if (current != '\\') {
                result.push_back(current);
                continue;
            }
            if (at_end()) {
                valid_ = false;
                return {};
            }
            const char escaped = input_[position_++];
            switch (escaped) {
            case 'n': result.push_back('\n'); break;
            case 'r': result.push_back('\r'); break;
            case 't': result.push_back('\t'); break;
            case 'b': result.push_back('\b'); break;
            case 'f': result.push_back('\f'); break;
            case 'v': result.push_back('\v'); break;
            case '\\': result.push_back('\\'); break;
            case '"': result.push_back('"'); break;
            default:
                if (escaped >= '0' && escaped <= '7') {
                    unsigned int code = static_cast<unsigned int>(escaped - '0');
                    for (int digit = 0; digit < 2 && !at_end(); ++digit) {
                        const char next = peek();
                        if (next < '0' || next > '7') {
                            break;
                        }
                        code = code * 8U + static_cast<unsigned int>(next - '0');
                        ++position_;
                    }
                    result.push_back(static_cast<char>(code & 0xFFU));
                } else {
                    result.push_back(escaped);
                }
                break;
            }
        }
        valid_ = false;
        return result;
    }

    std::string_view input_;
    std::size_t position_{0};
    std::size_t depth_{0};
    bool valid_{true};
};

[[nodiscard]] std::optional<MiValue> parse_payload(
    char type,
    std::string_view payload) {
    if (!payload.empty() && payload.front() == ',') {
        payload.remove_prefix(1);
    }
    if (type == '~' || type == '&' || type == '@') {
        return Parser(payload).parse();
    }
    if (payload.empty()) {
        MiValue empty;
        empty.kind = MiValue::Kind::tuple;
        return std::optional<MiValue>(std::move(empty));
    }
    const std::string wrapped = "{" + std::string(payload) + "}";
    return Parser(wrapped).parse();
}

}  // namespace

const MiValue* MiValue::field(std::string_view name) const {
    if (kind != Kind::tuple) {
        return nullptr;
    }
    const auto iterator = fields.find(std::string(name));
    return iterator == fields.end() ? nullptr : &iterator->second;
}

std::string MiValue::string_value() const {
    return kind == Kind::string || kind == Kind::opaque ? text : std::string{};
}

MiRecord parse_mi_record(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    MiRecord record;
    if (line.starts_with("(gdb)")) {
        record.valid = true;
        record.is_prompt = true;
        return record;
    }
    std::size_t position = 0;
    while (position < line.size()
           && std::isdigit(static_cast<unsigned char>(line[position])) != 0) {
        ++position;
    }
    record.token = std::string(line.substr(0, position));
    if (position >= line.size()) {
        return record;
    }
    record.type = line[position];
    ++position;
    std::string_view payload = line.substr(position);
    if (record.type == '^' || record.type == '*' || record.type == '='
        || record.type == '+') {
        const std::size_t comma = payload.find(',');
        record.name = std::string(payload.substr(0, comma));
        payload = comma == std::string_view::npos ? std::string_view{}
                                                  : payload.substr(comma);
    }
    auto value = parse_payload(record.type, payload);
    if (!value) {
        return record;
    }
    record.value = std::move(*value);
    record.valid = true;
    return record;
}

std::string mi_quote(std::string_view value) {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (const char character : value) {
        switch (character) {
        case '\\': quoted.append("\\\\"); break;
        case '"': quoted.append("\\\""); break;
        case '\n': quoted.append("\\n"); break;
        case '\r': quoted.append("\\r"); break;
        case '\t': quoted.append("\\t"); break;
        default: quoted.push_back(character); break;
        }
    }
    quoted.push_back('"');
    return quoted;
}

}  // namespace crystal::ide::detail
