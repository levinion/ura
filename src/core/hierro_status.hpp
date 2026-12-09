#pragma once

#include <string>
#include <utility>

#include <hierro/core/status.hpp>

namespace ura {

using hierro::Ok;
using hierro::Status;
using hierro::StatusOr;
using hierro::Error;
using ErrorCode = hierro::Code;
using hierro::InvalidArgument;
using hierro::NotFound;
using hierro::FailedPrecondition;
using hierro::IoError;
using hierro::Unsupported;
using hierro::ResourceExhausted;
using hierro::DeviceError;
using hierro::NotInitialized;
using hierro::Internal;
using hierro::to_string;

inline std::unexpected<Error> ScriptError(std::string message) {
  return hierro::InvalidArgument(std::move(message));
}

} // namespace ura
