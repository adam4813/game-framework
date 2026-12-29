#include "shader_build.hpp"

#include <spdlog/spdlog.h>

namespace engine::gfx {

namespace {

std::string_view Text(const wgpu::StringView text) {
	if (text.data == nullptr) return {};
	return text.length == wgpu::kStrlen ? std::string_view(text.data) : std::string_view(text.data, text.length);
}

wgpu::StringView View(const std::string_view text) { return {text.data(), text.size()}; }

} // namespace

struct ShaderBuild::Result {
	BuildState state{BuildState::Pending};
	std::vector<std::string> errors;
};

struct PipelineBuild::Result {
	BuildState state{BuildState::Pending};
	wgpu::RenderPipeline pipeline;
	wgpu::ComputePipeline compute;
};

ShaderBuild::ShaderBuild(const Gpu& gpu, const ShaderSource& source, const std::string_view label) :
		result_(std::make_shared<Result>()) {
	wgpu::ShaderSourceWGSL wgsl;
	wgsl.code = View(source.Text());
	const wgpu::ShaderModuleDescriptor descriptor{.nextInChain = &wgsl, .label = View(label)};
	// The compile errors are reported with their file and line below; the scope keeps the device from logging them a
	// second time, by the spliced source's line numbers, as an uncaught validation error.
	gpu.device.PushErrorScope(wgpu::ErrorFilter::Validation);
	module_ = gpu.device.CreateShaderModule(&descriptor);
	gpu.device.PopErrorScope(
		wgpu::CallbackMode::AllowSpontaneous,
		[](wgpu::PopErrorScopeStatus, wgpu::ErrorType, wgpu::StringView) {}
	);
	future_ = module_.GetCompilationInfo(
		wgpu::CallbackMode::WaitAnyOnly,
		[result = result_,
		 source,
		 name =
			 std::string{label}](const wgpu::CompilationInfoRequestStatus status, const wgpu::CompilationInfo* info) {
			if (status != wgpu::CompilationInfoRequestStatus::Success || info == nullptr) {
				result->errors.push_back(name + ": no compile result");
				result->state = BuildState::Failed;
				return;
			}
			for (size_t i = 0; i < info->messageCount; ++i) {
				const wgpu::CompilationMessage& message = info->messages[i];
				const std::string where =
					source.Locate(static_cast<uint32_t>(message.lineNum)) + ":" + std::to_string(message.linePos);
				if (message.type == wgpu::CompilationMessageType::Error) {
					result->errors.push_back(where + ": " + std::string{Text(message.message)});
					spdlog::error("[gfx] {}: {}", where, Text(message.message));
				}
				else {
					spdlog::warn("[gfx] {}: {}", where, Text(message.message));
				}
			}
			result->state = result->errors.empty() ? BuildState::Ready : BuildState::Failed;
		}
	);
	Poll(gpu.instance);
}

BuildState ShaderBuild::Poll(const wgpu::Instance& instance) {
	if (result_->state == BuildState::Pending) instance.WaitAny(future_, 0);
	return result_->state;
}

BuildState ShaderBuild::State() const { return result_->state; }

const std::vector<std::string>& ShaderBuild::Errors() const { return result_->errors; }

PipelineBuild::PipelineBuild(
	const Gpu& gpu,
	const wgpu::RenderPipelineDescriptor& descriptor,
	const std::string_view label,
	const PipelineMode mode
) : mode_(mode), result_(std::make_shared<Result>()) {
	if (mode == PipelineMode::Async) {
		future_ = gpu.device.CreateRenderPipelineAsync(
			&descriptor,
			wgpu::CallbackMode::WaitAnyOnly,
			[result = result_, name = std::string{label}](
				const wgpu::CreatePipelineAsyncStatus status,
				wgpu::RenderPipeline pipeline,
				const wgpu::StringView message
			) {
				if (status == wgpu::CreatePipelineAsyncStatus::Success) {
					result->pipeline = std::move(pipeline);
					result->state = BuildState::Ready;
					return;
				}
				result->state = BuildState::Failed;
				// Canceled: the instance went first (a lost device's Renderer dropped, or shutdown), so nothing failed.
				if (status != wgpu::CreatePipelineAsyncStatus::CallbackCancelled) {
					spdlog::error("[gfx] Pipeline '{}' failed: {}", name, Text(message));
				}
			}
		);
		Poll(gpu.instance);
		return;
	}
	gpu.device.PushErrorScope(wgpu::ErrorFilter::Validation);
	result_->pipeline = gpu.device.CreateRenderPipeline(&descriptor);
	PopScope(gpu, label);
}

PipelineBuild::PipelineBuild(
	const Gpu& gpu,
	const wgpu::ComputePipelineDescriptor& descriptor,
	const std::string_view label
) : result_(std::make_shared<Result>()) {
	gpu.device.PushErrorScope(wgpu::ErrorFilter::Validation);
	result_->compute = gpu.device.CreateComputePipeline(&descriptor);
	PopScope(gpu, label);
}

void PipelineBuild::PopScope(const Gpu& gpu, const std::string_view label) {
	future_ = gpu.device.PopErrorScope(
		wgpu::CallbackMode::WaitAnyOnly,
		[result = result_,
		 name = std::string{
			 label
		 }](const wgpu::PopErrorScopeStatus status, const wgpu::ErrorType type, const wgpu::StringView message) {
			if (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError) {
				result->state = BuildState::Ready;
				return;
			}
			result->state = BuildState::Failed;
			if (status != wgpu::PopErrorScopeStatus::CallbackCancelled) { // as above
				spdlog::error("[gfx] Pipeline '{}' failed: {}", name, Text(message));
			}
		}
	);
	Poll(gpu.instance);
}

BuildState PipelineBuild::Poll(const wgpu::Instance& instance) {
	if (result_ == nullptr) return BuildState::Failed;
	if (result_->state == BuildState::Pending) instance.WaitAny(future_, 0);
	return result_->state;
}

BuildState PipelineBuild::Wait(const Gpu& gpu, const uint64_t timeout_ns) {
	if (result_ == nullptr) return BuildState::Failed;
	if (result_->state == BuildState::Pending) gpu.instance.WaitAny(future_, gpu.timed_wait ? timeout_ns : 0);
	return result_->state;
}

BuildState PipelineBuild::State() const { return result_ != nullptr ? result_->state : BuildState::Failed; }

bool PipelineBuild::Usable() const {
	const BuildState state = State();
	return state == BuildState::Ready || (state == BuildState::Pending && mode_ == PipelineMode::Sync);
}

const wgpu::RenderPipeline& PipelineBuild::Pipeline() const {
	static const wgpu::RenderPipeline kNone;
	return result_ != nullptr ? result_->pipeline : kNone;
}

const wgpu::ComputePipeline& PipelineBuild::ComputePipeline() const {
	static const wgpu::ComputePipeline kNone;
	return result_ != nullptr ? result_->compute : kNone;
}

} // namespace engine::gfx
