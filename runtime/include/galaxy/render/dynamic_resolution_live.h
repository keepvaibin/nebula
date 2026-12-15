#pragma once

// The live switches dynamic resolution's step reads (DynamicResolution::picture_step), gathered in one place for every
// renderer: the renderer's offer, the two step walks and the log (--diagnostics), and a run of fixed steps.

#include "galaxy/host_extension.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/dynamic_resolution.h"
#include "galaxy/render/render_config.h"

namespace galaxy::render {

[[nodiscard]] inline ResolutionInputs live_resolution_inputs(double refresh_hz) noexcept {
    ResolutionInputs inputs;
    inputs.offered = dynamic_resolution_offered();
    inputs.walk_resolution = ::galaxy::diagnosing(::galaxy::kDiagnoseResolutionSteps);
    inputs.walk_detail = ::galaxy::diagnosing(::galaxy::kDiagnoseDetailSteps);
    inputs.fixed_steps = (::galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u;
    inputs.log_steps = ::galaxy::diagnosing(::galaxy::kDiagnoseResolutionSteps | ::galaxy::kDiagnosePresentStats);
    inputs.refresh_hz = refresh_hz;
    return inputs;
}

}  // namespace galaxy::render
