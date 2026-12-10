#pragma once

#include <string_view>

namespace ura::cli {

inline constexpr char zsh_completion_data[] = {
#embed URA_ZSH_COMPLETION_FILE
  ,
  '\0'
};
inline constexpr char bash_completion_data[] = {
#embed URA_BASH_COMPLETION_FILE
  ,
  '\0'
};
inline constexpr char fish_completion_data[] = {
#embed URA_FISH_COMPLETION_FILE
  ,
  '\0'
};

inline std::string_view zsh_completion() {
  return std::string_view(zsh_completion_data, sizeof(zsh_completion_data) - 1);
}

inline std::string_view bash_completion() {
  return std::string_view(
    bash_completion_data,
    sizeof(bash_completion_data) - 1
  );
}

inline std::string_view fish_completion() {
  return std::string_view(
    fish_completion_data,
    sizeof(fish_completion_data) - 1
  );
}

} // namespace ura::cli
