// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The compose pass on Metal (compose_rows.hlsl turned to MSL at build; its inputs in compose_rows_shape.h), as
// vk/compose_rows_vk.h for Vulkan: one dispatch a walk, with no encoder open, that writes the compose blocks' rows into
// the rows ring the draws read. The ring's buffer is tracked, so the draws after wait for the pass's writes.
//
// Plain C++ (mtl_context.h): Metal's objects are mtl::Object.
#pragma once

#include "galaxy/render/compose_rows_shape.h"
#include "galaxy/render/mtl/mtl_context.h"

namespace galaxy::render::mtl {

class ComposeRows {
public:
    ComposeRows() = default;
    ComposeRows(const ComposeRows&) = delete;
    ComposeRows& operator=(const ComposeRows&) = delete;
    ~ComposeRows() { shutdown(); }

    bool initialize();
    void shutdown() noexcept;
    [[nodiscard]] bool ready() const noexcept { return pipeline_ != nullptr; }

    // The pass over `ring` (id<MTLBuffer>, the rows ring's whole buffer) in `commands` (id<MTLCommandBuffer>).
    void record(Object commands, Object ring, const compose::Constants& constants);

private:
    Object pipeline_ = nullptr;  // id<MTLComputePipelineState>
};

}  // namespace galaxy::render::mtl
