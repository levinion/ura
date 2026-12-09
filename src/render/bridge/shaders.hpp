#pragma once

#include <cstdint>

// CMake points these at the generated SPIR-V files in the build directory.
// The quoted fallbacks keep the header self-describing for include-aware
// compilers and local tooling.
#ifndef URA_QUAD_SPV_FILE
  #define URA_QUAD_SPV_FILE "ura_quad.spv"
#endif
#ifndef URA_QUAD_BINDLESS_SPV_FILE
  #define URA_QUAD_BINDLESS_SPV_FILE "ura_quad.bindless.spv"
#endif

namespace ura::render::hierro_backend {

inline constexpr std::uint8_t ura_quad_spv[] = {
#embed URA_QUAD_SPV_FILE
};

inline constexpr std::uint8_t ura_quad_bindless_spv[] = {
#embed URA_QUAD_BINDLESS_SPV_FILE
};

} // namespace ura::render::hierro_backend
