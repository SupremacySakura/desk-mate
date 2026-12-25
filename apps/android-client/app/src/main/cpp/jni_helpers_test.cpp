#include "jni_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

void test_utf8_to_utf16_ascii_and_bmp() {
  using deskmate::android::jni_helpers::utf8_to_utf16;
  CHECK(utf8_to_utf16("").empty());
  CHECK(utf8_to_utf16("DeskMate 123") == u"DeskMate 123");
  // 2-byte UTF-8: U+00E9 ('é')
  CHECK(utf8_to_utf16("caf\xC3\xA9") == u"caf\u00E9");
  // 3-byte UTF-8: Chinese characters "桌伴" (U+684C U+4F34)
  CHECK(utf8_to_utf16("\xE6\xA1\x8C\xE4\xBC\xB4") == u"\u684C\u4F34");
}

void test_utf8_to_utf16_supplementary_surrogate_pairs() {
  using deskmate::android::jni_helpers::utf8_to_utf16;
  // 4-byte emoji: U+1F600 (😀) -> D83D DE00
  const std::u16string emoji = utf8_to_utf16("\xF0\x9F\x98\x80");
  CHECK(emoji.size() == 2);
  CHECK(emoji[0] == static_cast<char16_t>(0xD83D));
  CHECK(emoji[1] == static_cast<char16_t>(0xDE00));

  // 4-byte CJK Extension B: U+20000 (𠀀) -> D840 DC00
  const std::u16string cjk_ext_b = utf8_to_utf16("\xF0\xA0\x80\x80");
  CHECK(cjk_ext_b.size() == 2);
  CHECK(cjk_ext_b[0] == static_cast<char16_t>(0xD840));
  CHECK(cjk_ext_b[1] == static_cast<char16_t>(0xDC00));

  // Mixed ASCII + BMP + emoji
  const std::u16string mixed = utf8_to_utf16("A\xE6\xA1\x8C\xF0\x9F\x98\x80Z");
  CHECK(mixed.size() == 5);
  CHECK(mixed[0] == u'A');
  CHECK(mixed[1] == static_cast<char16_t>(0x684C));
  CHECK(mixed[2] == static_cast<char16_t>(0xD83D));
  CHECK(mixed[3] == static_cast<char16_t>(0xDE00));
  CHECK(mixed[4] == u'Z');
}

void test_utf8_to_utf16_embedded_nul_and_invalid_bytes() {
  using deskmate::android::jni_helpers::utf8_to_utf16;
  // Embedded NUL preserved without truncation
  const std::string_view with_nul("a\0b", 3);
  const std::u16string decoded_nul = utf8_to_utf16(with_nul);
  CHECK(decoded_nul.size() == 3);
  CHECK(decoded_nul[0] == u'a');
  CHECK(decoded_nul[1] == u'\0');
  CHECK(decoded_nul[2] == u'b');

  // Lone continuation byte -> U+FFFD
  CHECK(utf8_to_utf16("\x80") == u"\uFFFD");
  // Invalid lead bytes 0xC0 / 0xC1 (overlong 2-byte)
  CHECK(utf8_to_utf16("\xC0\xAF") == u"\uFFFD\uFFFD");
  // Overlong 3-byte for '/' (U+002F)
  CHECK(utf8_to_utf16("\xE0\x80\xAF")[0] == static_cast<char16_t>(0xFFFD));
  // UTF-16 surrogate code point U+D800 encoded in UTF-8
  CHECK(utf8_to_utf16("\xED\xA0\x80")[0] == static_cast<char16_t>(0xFFFD));
  // Out-of-range > U+10FFFF (U+110000)
  CHECK(utf8_to_utf16("\xF4\x90\x80\x80")[0] == static_cast<char16_t>(0xFFFD));
  // Truncated 4-byte sequence
  CHECK(utf8_to_utf16("\xF0\x9F\x98")[0] == static_cast<char16_t>(0xFFFD));
}

void test_validate_qr_luma_bounds() {
  using deskmate::android::jni_helpers::validate_qr_luma_bounds;
  CHECK(validate_qr_luma_bounds(21, 21, 21, 21 * 21));
  CHECK(!validate_qr_luma_bounds(20, 21, 21, 20 * 21));
  CHECK(!validate_qr_luma_bounds(21, 20, 21, 21 * 20));
  CHECK(!validate_qr_luma_bounds(100, 100, 99, 100 * 100));
  CHECK(!validate_qr_luma_bounds(100, 100, 100, 99 * 100 + 99));
  CHECK(validate_qr_luma_bounds(100, 100, 100, 99 * 100 + 100));
  CHECK(validate_qr_luma_bounds(1280, 720, 1280, 719 * 1280 + 1280));
  // Enforce max bounds
  CHECK(!validate_qr_luma_bounds(16385, 21, 16385, 16385LL * 21));
  CHECK(!validate_qr_luma_bounds(21, 16385, 21, 21LL * 16385));
  CHECK(!validate_qr_luma_bounds(21, 21, 32769, 32769LL * 21));
  // Would overflow 32-bit signed int if computed in int32
  CHECK(!validate_qr_luma_bounds(16384, 16384, 32768, 1000));
  CHECK(validate_qr_luma_bounds(16384, 16384, 32768,
                                16383LL * 32768LL + 16384LL));
  CHECK(!validate_qr_luma_bounds(
      std::numeric_limits<std::int32_t>::max(),
      std::numeric_limits<std::int32_t>::max(),
      std::numeric_limits<std::int32_t>::max(), 100));
  CHECK(!validate_qr_luma_bounds(21, 21, 21, -1));
}

}  // namespace

int main() {
  test_utf8_to_utf16_ascii_and_bmp();
  test_utf8_to_utf16_supplementary_surrogate_pairs();
  test_utf8_to_utf16_embedded_nul_and_invalid_bytes();
  test_validate_qr_luma_bounds();
  if (failures != 0) {
    std::fprintf(stderr, "%d jni_helpers test(s) failed\n", failures);
    return 1;
  }
  std::printf("all Android jni_helpers tests passed\n");
  return 0;
}
