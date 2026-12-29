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

// How a pipeline is made. Sync: CreateRenderPipeline, whose pipeline can be drawn with at once (the device reports a
// validation error later, caught in an error scope). Async: CreateRenderPipelineAsync, which compiles off the Frame's
// path; its pipeline exists only once the build is Ready.
enum class PipelineMode : uint8_t { Sync, Async };

// A pipeline being made. Failed when the device refused it (the message is logged once under `label`). A submission that
// uses a pipeline the device refuses is void as a whole.
class PipelineBuild {
public:
	PipelineBuild() = default; // nothing built: Failed
	PipelineBuild(
		const Gpu& gpu,
		const wgpu::RenderPipelineDescriptor& descriptor,
		std::string_view label,
		PipelineMode mode = PipelineMode::Sync
	);
	PipelineBuild(const Gpu& gpu, const wgpu::ComputePipelineDescriptor& descriptor, std::string_view label); // Sync

	BuildState Poll(const wgpu::Instance& instance);
	// Waits up to `timeout_ns` for a Pending build where the GPU can wait (Gpu::timed_wait); polls where it can't.
	BuildState Wait(const Gpu& gpu, uint64_t timeout_ns);
	[[nodiscard]] BuildState State() const;
	[[nodiscard]] PipelineMode Mode() const { return mode_; }
	// Whether a draw may use Pipeline() now: a Sync build unless it Failed, an Async one once Ready.
	[[nodiscard]] bool Usable() const;
	[[nodiscard]] const wgpu::RenderPipeline& Pipeline() const;
	[[nodiscard]] const wgpu::ComputePipeline& ComputePipeline() const;

	struct Result;

private:
	// Ends the error scope the pipeline was made in, which answers whether the device accepted it.
	void PopScope(const Gpu& gpu, std::string_view label);

	PipelineMode mode_{PipelineMode::Sync};
	wgpu::Future future_{};
	std::shared_ptr<Result> result_;
};

} // namespace engine::gfx
