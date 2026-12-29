#pragma once

#include "interaction/application/status_application.h"
#include "interaction/viewmodel/status_view_model.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

namespace template_ext::interaction
{

// Minimal Controller skeleton. It translates one external request into an
// Application call and hands back the pure-value ViewModel; it holds no
// business rules, no engine access and no rendering logic. The View remains in
// src/extension (or a downstream adapter) and is the only layer that speaks
// Pawn/console output.
class StatusController
{
public:
    explicit StatusController(
        const StatusApplication &application
            STRICT_LIFETIME_CAPTURE_BY_THIS) noexcept
        : application_(&application)
    {
    }

    // Application is borrowed for the lifetime of this Controller; the caller
    // keeps it alive longer (e.g. as a composition-root member).
    [[nodiscard]] Result<StatusViewModel> Handle() const
    {
        return application_->Refresh();
    }

private:
    const StatusApplication *application_;
};

} // namespace template_ext::interaction
