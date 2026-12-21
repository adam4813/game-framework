// wasm_webgpu.js — injected before the WASM module via --pre-js, in the WebGPU build only (ENGINE_RENDERER=webgpu).
//
// 1. Asks for the GPU device (with timestamp-query where the browser offers it) while the wasm downloads. main waits for it (a run dependency), so the engine starts with a
//    device and needs no Asyncify; gfx::StartGpu imports Module.webgpuDevice. It checks a secure context,
//    navigator.gpu, an adapter, the adapter's core limits and requestDevice; at the first that fails, the status line
//    says why in one sentence (MESSAGES), one console error has the step, the adapter and the short limit, and main
//    never runs. There is no software fallback on the web.
//    After a loss it asks again when the engine wants a new device (Module.restartWebGpu), and tells the engine of a
//    lost one (Module.webgpuLost).
// 2. Sizes the canvas with CSS, so the SDL3 window follows the page instead of setting the canvas's size itself.
// 3. Turns a refused pointer lock into a warning.

(function () {
	// Tells the shell (tools/wasm_shell.html) to skip its WebGL 2 check: this page's checks are the ones below.
	Module["drawsWithWebGpu"] = true;
	var canvas = Module["canvas"];
	canvas.style.width = "100vw";
	canvas.style.height = "100dvh";

	// SDL asks for the pointer lock without handling a refusal (no focus, an iframe without the permission), which
	// would surface as an uncaught error. The engine reads the lock the browser holds and asks again on the next press,
	// so a refusal is only worth a warning.
	window.addEventListener("unhandledrejection", function (event) {
		var message = String(event.reason && event.reason.message);
		if (/pointer ?lock/i.test(message)) {
			event.preventDefault();
			console.warn("Pointer lock refused: " + message);
		}
	});

	// The sentences a player sees when the browser can't run the game, from render phase 2's strings table (#149,
	// section 9). This is the one place the web target keeps them; the desktop's are in
	// src/engine/gfx/startup/gpu_messages.hpp, and the two say the same where both apply.
	var MESSAGES = {
		insecure: "This page must be served over HTTPS to run.",
		noWebGpu: "This browser doesn't support WebGPU. Try a recent Chrome or Edge.",
		noAdapter: "WebGPU is turned off or no GPU was found. Try a recent Chrome or Edge.",
		unmet: "Your GPU doesn't meet this game's needs. Try a recent Chrome or Edge on another device.",
	};

	// WebGPU's core limits (the defaults a device gets), which the engine's layouts and passes are written against
	// (src/engine/gfx/README.md, "Bind groups"). An adapter below one, such as a compatibility-mode one, can't run the
	// game. A limit the browser doesn't report is skipped.
	var CORE_MAX_LIMITS = {
		maxTextureDimension1D: 8192, maxTextureDimension2D: 8192, maxTextureDimension3D: 2048,
		maxTextureArrayLayers: 256, maxBindGroups: 4, maxBindingsPerBindGroup: 1000,
		maxDynamicUniformBuffersPerPipelineLayout: 8, maxDynamicStorageBuffersPerPipelineLayout: 4,
		maxSampledTexturesPerShaderStage: 16, maxSamplersPerShaderStage: 16, maxStorageBuffersPerShaderStage: 8,
		maxStorageTexturesPerShaderStage: 4, maxUniformBuffersPerShaderStage: 12, maxUniformBufferBindingSize: 65536,
		maxStorageBufferBindingSize: 134217728, maxVertexBuffers: 8, maxBufferSize: 268435456, maxVertexAttributes: 16,
		maxVertexBufferArrayStride: 2048, maxInterStageShaderVariables: 16, maxColorAttachments: 8,
		maxColorAttachmentBytesPerSample: 32, maxComputeWorkgroupStorageSize: 16384,
		maxComputeInvocationsPerWorkgroup: 256, maxComputeWorkgroupSizeX: 256, maxComputeWorkgroupSizeY: 256,
		maxComputeWorkgroupSizeZ: 64, maxComputeWorkgroupsPerDimension: 65535,
	};
	var CORE_ALIGNMENT_LIMITS = { minUniformBufferOffsetAlignment: 256, minStorageBufferOffsetAlignment: 256 };

	// The first core limit `limits` falls short of, as "name: has X, needs Y", or "" when it meets them all.
	function shortLimit(limits) {
		for (var name in CORE_MAX_LIMITS) {
			if (limits[name] !== undefined && limits[name] < CORE_MAX_LIMITS[name]) {
				return name + ": has " + limits[name] + ", needs " + CORE_MAX_LIMITS[name];
			}
		}
		for (var alignment in CORE_ALIGNMENT_LIMITS) {
			if (limits[alignment] !== undefined && limits[alignment] > CORE_ALIGNMENT_LIMITS[alignment]) {
				return alignment + ": has " + limits[alignment] + ", needs " + CORE_ALIGNMENT_LIMITS[alignment];
			}
		}
		return "";
	}

	// Why the game can't start: the sentence for the player, and for the console the failing step, the adapter (once
	// there is one) and the limit it falls short of (when that was the step).
	function Refusal(sentence, step, adapter, limit) {
		this.sentence = sentence;
		this.step = step;
		this.adapter = adapter || "";
		this.limit = limit || "";
	}

	// Shown in place of the game, so it stays: later status updates would hide it. One console error says why.
	function refuse(refusal) {
		var detail = "WebGPU: " + refusal.step;
		if (refusal.adapter) {
			detail += "; adapter: " + refusal.adapter;
		}
		if (refusal.limit) {
			detail += "; short limit " + refusal.limit;
		}
		console.error(detail);
		Module["setStatus"](refusal.sentence);
		Module["setStatus"] = function () {};
	}

	// The order the WebGPU spec checks in: secure context, navigator.gpu, adapter, its limits, device.
	function acquire() {
		if (!window.isSecureContext) {
			return Promise.reject(new Refusal(MESSAGES.insecure, "not a secure context (" + location.origin + ")"));
		}
		if (!navigator.gpu) {
			return Promise.reject(new Refusal(MESSAGES.noWebGpu, "no navigator.gpu"));
		}
		return navigator.gpu.requestAdapter({ powerPreference: "high-performance" }).then(function (adapter) {
			if (!adapter) {
				throw new Refusal(MESSAGES.noAdapter, "requestAdapter gave none");
			}
			var info = adapter.info || {};
			// For the image tests, which assert which adapter they drew on (the browser gives no vendor or device ID),
			// and the debug panel's GPU line.
			Module["webgpuAdapterInfo"] = { vendor: info.vendor || "", architecture: info.architecture || "" };
			var name = [info.vendor, info.architecture, info.description].filter(Boolean).join(" ") || "unnamed";
			console.log("WebGPU adapter: " + name);
			var limit = shortLimit(adapter.limits);
			if (limit) {
				throw new Refusal(MESSAGES.unmet, "the adapter is below WebGPU's core limits", name, limit);
			}
			// GPU time per pass (gfx::GpuTimer) where the browser offers it; it rounds the times to 100 us.
			var features = adapter.features.has("timestamp-query") ? ["timestamp-query"] : [];
			return adapter.requestDevice({ requiredFeatures: features }).catch(function (error) {
				throw new Refusal(MESSAGES.unmet, "requestDevice failed: " + error, name);
			});
		}).then(function (device) {
			// Counted for the image tests, which fail on any.
			Module["webgpuErrors"] = 0;
			device.onuncapturederror = function (event) {
				Module["webgpuErrors"]++;
				console.error("WebGPU error: " + event.error.message);
			};
			// Told to gfx::DeviceLostReason, which recovers (the engine logs it), for the device the engine draws on: a
			// device it replaced is lost too, and that isn't news. The engine never destroys its device, so "destroyed"
			// is a test losing it on purpose and counts as well.
			device.lost.then(function (lost) {
				if (Module["webgpuDevice"] === device) {
					Module["webgpuLost"] = lost.message || lost.reason || "the browser gave no reason";
				}
			});
			return device;
		});
	}

	// After a loss, gfx::RestartGpu asks for a new device through this, each Frame until it has an answer: undefined
	// while the browser is asking (the first call starts it), "" once the new device is Module.webgpuDevice, else why
	// there is none, after which the next call asks again. Nothing is shown here: the engine decides when to give up.
	var restart = null;
	Module["restartWebGpu"] = function () {
		if (!restart) {
			var asking = (restart = { done: false, error: "" });
			acquire().then(function (gpuDevice) {
				Module["webgpuDevice"] = gpuDevice;
				delete Module["webgpuLost"];
				asking.done = true;
			}, function (reason) {
				asking.error = (reason instanceof Refusal ? reason.step : String(reason)) || "no reason given";
				asking.done = true;
			});
			return undefined;
		}
		if (!restart.done) {
			return undefined;
		}
		var error = restart.error;
		restart = null;
		return error;
	};

	var device = acquire();
	device.catch(function () {}); // reported once main would start, below

	Module["preRun"] = [].concat(Module["preRun"] || [], function () {
		addRunDependency("webgpu-device");
		device.then(function (gpuDevice) {
			Module["webgpuDevice"] = gpuDevice;
			removeRunDependency("webgpu-device");
		}, function (reason) {
			// requestAdapter itself can throw (a browser bug, a blocked GPU process): no adapter, as far as a player can tell.
			refuse(reason instanceof Refusal ? reason : new Refusal(MESSAGES.noAdapter, "requestAdapter threw: " + reason));
		});
	});
})();
