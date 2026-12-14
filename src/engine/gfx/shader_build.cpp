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
		[result = result_, source, name = std::string{label}](
			const wgpu::CompilationInfoRequestStatus status,
			const wgpu::CompilationInfo* info
		) {
			if (status != wgpu::CompilationInfoRequestStatus::Success || info == nullptr) {
				result->errors.push_back(name + ": no compile result");
				result->state = BuildState::Failed;
				return;
			}
			for (size_t i = 0; i < info->messageCount; ++i) {
				const wgpu::CompilationMessage& message = info->messages[i];
				const std::string where = source.Locate(static_cast<uint32_t>(message.lineNum)) + ":"
										  + std::to_string(message.linePos);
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
	const std::string_view label
) :
		result_(std::make_shared<Result>()) {
	gpu.device.PushErrorScope(wgpu::ErrorFilter::Validation);
	pipeline_ = gpu.device.CreateRenderPipeline(&descriptor);
	future_ = gpu.device.PopErrorScope(
		wgpu::CallbackMode::WaitAnyOnly,
		[result = result_, name = std::string{label}](
			const wgpu::PopErrorScopeStatus status,
			const wgpu::ErrorType type,
			const wgpu::StringView message
		) {
			if (status == wgpu::PopErrorScopeStatus::Success && type == wgpu::ErrorType::NoError) {
				result->state = BuildState::Ready;
				return;
			}
			spdlog::error("[gfx] Pipeline '{}' failed: {}", name, Text(message));
			result->state = BuildState::Failed;
		}
	);
	Poll(gpu.instance);
}

BuildState PipelineBuild::Poll(const wgpu::Instance& instance) {
	if (result_ == nullptr) return BuildState::Failed;
	if (result_->state == BuildState::Pending) instance.WaitAny(future_, 0);
	return result_->state;
}

BuildState PipelineBuild::State() const { return result_ != nullptr ? result_->state : BuildState::Failed; }

} // namespace engine::gfx
