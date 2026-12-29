#include "cold/hot_error_format.h"

namespace template_ext::hot_detail
{

const char* HotStatusName(HotStatus status) noexcept
{
    switch (status)
    {
    case HotStatus::Ok:
        return "Ok";
    case HotStatus::InvalidArgument:
        return "InvalidArgument";
    case HotStatus::InvalidPhase:
        return "InvalidPhase";
    case HotStatus::TimerPoolFull:
        return "TimerPoolFull";
    case HotStatus::TimerNotFound:
        return "TimerNotFound";
    case HotStatus::StaleHandle:
        return "StaleHandle";
    case HotStatus::ObserverTableFull:
        return "ObserverTableFull";
    default:
        return "Unknown";
    }
}

Error ToHotError(HotStatus status)
{
    switch (status)
    {
    case HotStatus::Ok:
        return Error{ErrorKind::Other, "hot: ok"};
    case HotStatus::InvalidArgument:
        return Error{ErrorKind::InvalidArgument, "hot: invalid argument"};
    case HotStatus::InvalidPhase:
        return Error{ErrorKind::Conflict, "hot: invalid phase"};
    case HotStatus::TimerPoolFull:
        return Error{ErrorKind::Conflict, "hot: timer pool full"};
    case HotStatus::TimerNotFound:
        return Error{ErrorKind::NotFound, "hot: timer not found"};
    case HotStatus::StaleHandle:
        return Error{ErrorKind::Conflict, "hot: stale timer handle"};
    case HotStatus::ObserverTableFull:
        return Error{ErrorKind::Conflict, "hot: observer table full"};
    default:
        return Error{ErrorKind::Other, "hot: unknown status"};
    }
}

} // namespace template_ext::hot_detail
