# API domains

`api.hpp` declares the Lua-facing API. Implementations are split by domain:

- `core.cpp`: lifecycle, timers, environment, JSON/userdata, Lua print
- `window.cpp`: toplevel queries, geometry, focus, tags, animations
- `output.cpp`: output queries, geometry, scale, DPMS, tags and workspace layout
- `seat.cpp`: seat, cursor, keybindings, idle and keyboard device APIs
- `effect.cpp`: effect/texture registration, uniforms and per-window effects

Protocol C entry points remain in their owning source files outside this
directory.
