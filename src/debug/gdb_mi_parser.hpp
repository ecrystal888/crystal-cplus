#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crystal::ide::detail {

struct MiValue {
    enum class Kind {
        opaque,
        string,
        tuple,
        list,
    };

    Kind kind{Kind::opaque};
    std::string text;
    std::map<std::string, MiValue> fields;
    std::vector<MiValue> items;

    [[nodiscard]] const MiValue* field(std::string_view name) const;
    [[nodiscard]] std::string string_value() const;
};

struct MiRecord {
    bool valid{false};
    bool is_prompt{false};
    std::string token;
    char type{0};
    std::string name;
    MiValue value;
};

[[nodiscard]] MiRecord parse_mi_record(std::string_view line);
[[nodiscard]] std::string mi_quote(std::string_view value);

}  // namespace crystal::ide::detail
