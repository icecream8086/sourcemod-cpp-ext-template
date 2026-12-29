#include "interaction/example/status_example.h"

#include "interaction/application/status_application.h"
#include "interaction/controller/status_controller.h"

namespace template_ext::interaction::example
{

Result<StatusViewModel> RunStatusExample(Clock &clock, EventSink &sink)
{
    StatusApplication application{clock, sink};
    StatusController controller{application};
    return controller.Handle();
}

} // namespace template_ext::interaction::example
