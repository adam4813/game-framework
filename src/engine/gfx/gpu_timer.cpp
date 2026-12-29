#include "gpu_timer.hpp"

#include <algorithm>

#include <spdlog/spdlog.h>

namespace engine::gfx {

namespace {

// The row's begin and end, and one spare for each: a browser has a timed pass write both of its timestamps, so a group's
// first pass ends on a spare and its last one begins on the other.
constexpr uint32_t kTimestampsPerPass = 4;
constexpr uint32_t kBegin = 0;
constexpr uint32_t kSpareEnd = 1;
constexpr uint32_t kSpareBegin = 2;
constexpr uint32_t kEnd = 3;
constexpr uint64_t kTimestampSize = sizeof(uint64_t);
constexpr uint64_t kBytesPerPass = kTimestampsPerPass * kTimestampSize;
constexpr double kNanosecondsPerMs = 1'000'000.0;

} // namespace

GpuTimer::GpuTimer(const Gpu& gpu) {
	if (!gpu.device.HasFeature(wgpu::FeatureName::TimestampQuery)) {
		return;
	}
	const wgpu::QuerySetDescriptor query_set{
		.label = "GpuTimer queries",
		.type = wgpu::QueryType::Timestamp,
		.count = kMaxPasses * kTimestampsPerPass,
	};
	querySet_ = gpu.device.CreateQuerySet(&query_set);
	const wgpu::BufferDescriptor resolve{
		.label = "GpuTimer resolve",
		.usage = wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc,
		.size = kMaxPasses * kBytesPerPass,
	};
	resolve_ = gpu.device.CreateBuffer(&resolve);
	for (auto& slot : ring_) {
		const wgpu::BufferDescriptor readback{
			.label = "GpuTimer readback",
			.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst,
			.size = kMaxPasses * kBytesPerPass,
		};
		slot = std::make_shared<Readback>();
		slot->buffer = gpu.device.CreateBuffer(&readback);
	}
	latest_.reserve(kMaxPasses);
}

void GpuTimer::BeginFrame() {
	current_ = nullptr;
	if (!Supported()) {
		return;
	}
	const auto free =
		std::ranges::find_if(ring_, [](const auto& slot) { return slot->state == Readback::State::Free; });
	if (free == ring_.end()) {
		return; // every buffer is still on its way back: this Frame goes untimed rather than wait
	}
	current_ = free->get();
	current_->count = 0;
}

const wgpu::PassTimestampWrites*
GpuTimer::TimePass(const std::string_view pass, const uint32_t index, const uint32_t count) {
	if (current_ == nullptr) {
		return nullptr;
	}
	const bool first = index == 0;
	const bool last = index + 1 == count;
	if (first) {
		groupTimed_ = current_->count < kMaxPasses;
		if (groupTimed_) {
			current_->passes[current_->count++] = pass;
		}
		else if (!overflowLogged_) {
			overflowLogged_ = true;
			spdlog::warn("[gfx] GpuTimer times {} passes a Frame; '{}' and later ones go untimed", kMaxPasses, pass);
		}
	}
	if (!groupTimed_ || (!first && !last)) {
		return nullptr;
	}
	const uint32_t row = (current_->count - 1) * kTimestampsPerPass;
	writes_ = {
		.querySet = querySet_,
		.beginningOfPassWriteIndex = row + (first ? kBegin : kSpareBegin),
		.endOfPassWriteIndex = row + (last ? kEnd : kSpareEnd),
	};
	return &writes_;
}

void GpuTimer::Resolve(const wgpu::CommandEncoder& encoder) {
	if (current_ == nullptr || current_->count == 0) {
		return;
	}
	encoder.ResolveQuerySet(querySet_, 0, current_->count * kTimestampsPerPass, resolve_, 0);
	encoder.CopyBufferToBuffer(resolve_, 0, current_->buffer, 0, current_->count * kBytesPerPass);
}

void GpuTimer::Submitted() {
	if (current_ == nullptr || current_->count == 0) {
		current_ = nullptr;
		return;
	}
	const auto slot = *std::ranges::find_if(ring_, [this](const auto& s) { return s.get() == current_; });
	current_ = nullptr;
	slot->frame = ++frames_;
	slot->state = Readback::State::Mapping;
	// The callback holds the slot, so it may run after the timer is gone (a mapping cancelled at shutdown).
	slot->buffer.MapAsync(
		wgpu::MapMode::Read,
		0,
		slot->count * kBytesPerPass,
		wgpu::CallbackMode::AllowProcessEvents,
		[slot](const wgpu::MapAsyncStatus status, wgpu::StringView) {
			slot->state = status == wgpu::MapAsyncStatus::Success ? Readback::State::Mapped : Readback::State::Free;
		}
	);
}

std::span<const GpuTimer::PassTime> GpuTimer::TakeLatest() {
	latest_.clear();
	Readback* newest = nullptr;
	for (const auto& slot : ring_) {
		if (slot && slot->state == Readback::State::Mapped && (newest == nullptr || slot->frame > newest->frame)) {
			newest = slot.get();
		}
	}
	if (newest != nullptr) {
		const auto* timestamps =
			static_cast<const uint64_t*>(newest->buffer.GetConstMappedRange(0, newest->count * kBytesPerPass));
		for (uint32_t i = 0; i < newest->count; ++i) {
			const uint64_t begin = timestamps[i * kTimestampsPerPass + kBegin];
			const uint64_t end = timestamps[i * kTimestampsPerPass + kEnd];
			// A rounded (or reset) clock can put the end before the begin: the pass took no measurable time.
			const double ms = end > begin ? static_cast<double>(end - begin) / kNanosecondsPerMs : 0.0;
			latest_.push_back({.pass = newest->passes[i], .ms = ms});
		}
	}
	for (const auto& slot : ring_) {
		if (slot && slot->state == Readback::State::Mapped) {
			slot->buffer.Unmap();
			slot->state = Readback::State::Free;
		}
	}
	return latest_;
}

} // namespace engine::gfx
