#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "gpu.hpp"
#include "shaders/shader_source.hpp"

namespace engine::gfx {

// Where a shader or pipeline build stands. Dawn on desktop answers at once; a browser answers in a later Frame, so a
// build checked in the Frame it started can still be Pending there.
enum class BuildState : uint8_t { Pending, Ready, Failed };

// A WGSL module being compiled. Its result comes back through the compilation info, checked without waiting (Poll).
// On failure each error is logged once as `[gfx] <file:line>:<column>: <message>`, the file and line found through the
// source's line map, and the build is Failed: draw something else (the fallback), never the module.
class ShaderBuild {
public:
	ShaderBuild(const Gpu& gpu, const ShaderSource& source, std::string_view label);

	// Checks for the compile result without waiting, and returns where the build stands.
	BuildState Poll(const wgpu::Instance& instance);
	[[nodiscard]] BuildState State() const;
	[[nodiscard]] const wgpu::ShaderModule& Module() const { return module_; }
	// The errors, each "file:line:column: message", once the build Failed.
	[[nodiscard]] const std::vector<std::string>& Errors() const;

	struct Result; // shared with the compile callback, which may outlive the build

private:
	wgpu::ShaderModule module_;
	wgpu::Future future_{};
	std::shared_ptr<Result> result_;
};

// A render pipeline being made, its validation error caught in an error scope rather than reported as uncaught.
// Failed when the device refused it (the message is logged once under `label`).
class PipelineBuild {
public:
	PipelineBuild() = default; // nothing built: Failed
	PipelineBuild(const Gpu& gpu, const wgpu::RenderPipelineDescriptor& descriptor, std::string_view label);

	BuildState Poll(const wgpu::Instance& instance);
	[[nodiscard]] BuildState State() const;
	[[nodiscard]] const wgpu::RenderPipeline& Pipeline() const { return pipeline_; }

	struct Result;

private:
	wgpu::RenderPipeline pipeline_;
	wgpu::Future future_{};
	std::shared_ptr<Result> result_;
};

} // namespace engine::gfx
