#include "ura/plugins/plugins.hpp"

namespace ura {

hierro::Status to_hierro_status(const ura::Status& status) {
  if (status)
    return hierro::Ok();
  return to_hierro_status(status.error());
}

hierro::Status to_hierro_status(const ura::Error& error) {
  switch (error.code) {
    case ErrorCode::InvalidArgument:
    case ErrorCode::ScriptError:
      return hierro::InvalidArgument(error.message);
    case ErrorCode::NotFound:
      return hierro::NotFound(error.message);
    case ErrorCode::FailedPrecondition:
      return hierro::FailedPrecondition(error.message);
    case ErrorCode::IoError:
      return hierro::IoError(error.message);
    case ErrorCode::Unsupported:
      return hierro::Unsupported(error.message);
    case ErrorCode::ResourceExhausted:
      return hierro::ResourceExhausted(error.message);
    case ErrorCode::DeviceError:
      return hierro::DeviceError(error.message);
    case ErrorCode::NotInitialized:
      return hierro::NotInitialized(error.message);
    case ErrorCode::Internal:
      return hierro::Internal(error.message);
  }
  return hierro::Internal(error.message);
}

} // namespace ura
