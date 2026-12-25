#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::platform::detail {

// Self-contained JSON value representation for update-manifest.json.
struct JsonVal {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type{Type::Null};
  bool bool_val{false};
  std::uint64_t uint_val{0};
  bool valid_uint{false};
  std::string str_val;
  std::vector<JsonVal> arr_val;
  // The members are held by pointer: `std::pair<std::string, JsonVal>` would
  // instantiate pair with an incomplete JsonVal, which libstdc++ 15 rejects
  // ("arithmetic on a pointer to an incomplete type"). std::vector<JsonVal>
  // itself stays legal because vector supports incomplete types.
  std::vector<std::pair<std::string, std::unique_ptr<JsonVal>>> obj_val;

  [[nodiscard]] const JsonVal* find(std::string_view key) const;
};

class MiniJsonParser {
 public:
  static constexpr int kMaxJsonDepth = 32;

  explicit MiniJsonParser(std::string_view src) : src_(src) {}

  bool parse(JsonVal& out);

 private:
  void skip_ws();
  bool consume(char expected);
  bool parse_value(JsonVal& out, int depth);
  bool parse_hex4(unsigned& code);
  bool parse_string(std::string& out);
  bool parse_number(JsonVal& out);
  bool parse_array(JsonVal& out, int depth);
  bool parse_object(JsonVal& out, int depth);

  std::string_view src_;
  std::size_t pos_{0};
};

}  // namespace deskmate::platform::detail
