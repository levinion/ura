#pragma once

#include <memory>

#include "ura/scene/frame_plan.hpp"

namespace ura {

// Builds the immutable scene snapshot consumed by the frame-planning stage.
// This must run on the main thread: it walks wlroots surface trees, reads
// surface textures and timelines, and is not safe to parallelize with wlroots.
// The builder keeps its task list and the output vectors' capacity across
// frames.
class UraFrameWorldBuilder {
public:
  UraFrameWorldBuilder();
  ~UraFrameWorldBuilder();

  UraFrameWorldBuilder(const UraFrameWorldBuilder&) = delete;
  UraFrameWorldBuilder& operator=(const UraFrameWorldBuilder&) = delete;

  void build(FrameWorldSnapshot& out);

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace ura
