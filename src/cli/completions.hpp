#pragma once

#include <string_view>

namespace ura::cli {

inline constexpr char zsh_completion_data[] = {
#embed URA_ZSH_COMPLETION_FILE
  ,
  '\0'
};

inline std::string_view zsh_completion() {
  return std::string_view(zsh_completion_data, sizeof(zsh_completion_data) - 1);
}

} // namespace ura::cli
