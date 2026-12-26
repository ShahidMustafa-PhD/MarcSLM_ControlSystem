#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace Marc {

struct JsoncStripResult {
    bool        ok            = false;
    std::string stripped;
    std::string error_message;
    std::size_t error_line    = 0;
};

/**
 * @brief String-literal-aware JSONC comment stripper.
 *
 * - Strips optional leading UTF-8 BOM (\xEF\xBB\xBF).
 * - Preserves all characters inside double-quoted JSON strings verbatim
 *   (including "//", block-comment delimiters, escaped quotes \" and escaped backslashes \\).
 * - Strips single-line (// ...) comments while preserving line breaks (\r\n / \n).
 * - Strips block comments (/ * ... * /) while preserving internal \n line breaks
 *   so downstream JSON parse errors report exact original line numbers.
 * - Fails cleanly with a descriptive diagnostic on unterminated / * block comments.
 */
JsoncStripResult strip_jsonc_comments(std::string_view input,
                                      const std::string& source_label = "");

/**
 * @brief Reads a UTF-8 JSONC file from disk and strips comments via strip_jsonc_comments().
 */
JsoncStripResult load_and_strip_jsonc_file(const std::filesystem::path& filepath);

} // namespace Marc
