// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace moon::terrain {

// The persistent device owns the shader. Each reference owns its DEM and a
// bounded pair of strip buffers, released even on cancellation or failure.
struct Dispatch {
    virtual ~Dispatch() = default;
    virtual void run(const float *coords, const float *params, std::uint32_t *values, int count) = 0;
};

struct Backend {
    std::string name;
    virtual ~Backend() = default;
    virtual std::unique_ptr<Dispatch> prepare(const float *dem, int cells, int capacity) = 0;
};

std::unique_ptr<Backend> openDevice();

} // namespace moon::terrain
