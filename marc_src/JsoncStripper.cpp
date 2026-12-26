#include "JsoncStripper.hpp"

#include <fstream>
#include <sstream>

namespace Marc {

JsoncStripResult strip_jsonc_comments(std::string_view input,
                                      const std::string& source_label) {
    JsoncStripResult result;
    result.stripped.reserve(input.size());

    std::size_t i = 0;
    const std::size_t n = input.size();

    // Strip optional leading UTF-8 BOM (0xEF 0xBB 0xBF)
    if (n >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
        i = 3;
    }

    enum class State {
        Normal,
        InString,
        LineComment,
        BlockComment
    };

    State state = State::Normal;
    bool escape_next = false;
    std::size_t line = 1;
    std::size_t block_comment_start_line = 0;

    while (i < n) {
        const char c = input[i];

        switch (state) {
            case State::Normal: {
                if (c == '"') {
                    result.stripped.push_back(c);
                    state = State::InString;
                    escape_next = false;
                    ++i;
                } else if (c == '/' && i + 1 < n && input[i + 1] == '/') {
                    state = State::LineComment;
                    i += 2;
                } else if (c == '/' && i + 1 < n && input[i + 1] == '*') {
                    state = State::BlockComment;
                    block_comment_start_line = line;
                    i += 2;
                } else {
                    if (c == '\n') {
                        ++line;
                    }
                    result.stripped.push_back(c);
                    ++i;
                }
                break;
            }

            case State::InString: {
                result.stripped.push_back(c);
                if (c == '\n') {
                    ++line;
                }
                if (escape_next) {
                    escape_next = false;
                } else if (c == '\\') {
                    escape_next = true;
                } else if (c == '"') {
                    state = State::Normal;
                }
                ++i;
                break;
            }

            case State::LineComment: {
                if (c == '\r') {
                    if (i + 1 < n && input[i + 1] == '\n') {
                        result.stripped.push_back('\r');
                        result.stripped.push_back('\n');
                        ++line;
                        i += 2;
                    } else {
                        result.stripped.push_back('\r');
                        ++i;
                    }
                    state = State::Normal;
                } else if (c == '\n') {
                    result.stripped.push_back('\n');
                    ++line;
                    state = State::Normal;
                    ++i;
                } else {
                    ++i;
                }
                break;
            }

            case State::BlockComment: {
                if (c == '*' && i + 1 < n && input[i + 1] == '/') {
                    state = State::Normal;
                    i += 2;
                } else {
                    if (c == '\n') {
                        result.stripped.push_back('\n');
                        ++line;
                    }
                    ++i;
                }
                break;
            }
        }
    }

    if (state == State::BlockComment) {
        result.ok = false;
        result.stripped.clear();
        result.error_line = block_comment_start_line;
        std::ostringstream oss;
        oss << "Unterminated JSONC block comment '/*' starting at line "
            << block_comment_start_line;
        if (!source_label.empty()) {
            oss << " in '" << source_label << "'";
        }
        oss << ".";
        result.error_message = oss.str();
        return result;
    }

    result.ok = true;
    return result;
}

JsoncStripResult load_and_strip_jsonc_file(const std::filesystem::path& filepath) {
    JsoncStripResult result;
    const std::string path_str = filepath.string();

    if (filepath.empty()) {
        result.error_message = "JSONC configuration file path is empty.";
        return result;
    }

    std::error_code ec;
    if (!std::filesystem::exists(filepath, ec) || ec) {
        result.error_message = "Configuration file does not exist: '" + path_str + "'.";
        return result;
    }

    std::ifstream file(filepath, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        result.error_message = "Failed to open configuration file: '" + path_str + "'.";
        return result;
    }

    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad()) {
        result.error_message = "I/O error reading configuration file: '" + path_str + "'.";
        return result;
    }

    return strip_jsonc_comments(buffer.str(), path_str);
}

} // namespace Marc
