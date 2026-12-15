// wasm_webgpu.js — injected before the WASM module via --pre-js, in the WebGPU build only (ENGINE_RENDERER=webgpu).
//
// 1. Asks for the GPU device (with timestamp-query where the browser offers it) while the wasm downloads. main waits for it (a run dependency), so the engine starts with a
//    device and needs no Asyncify; gfx::StartGpu imports Module.webgpuDevice. Without one, the status line says why in
//    one sentence, the console has the failing step, and main never runs.
// 2. Sizes the canvas with CSS, so the SDL3 window follows the page instead of setting the canvas's size itself.
// 3. Turns a refused pointer lock into a warning.

(function () {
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

	// Shown in place of the game, so it stays: later status updates would hide it.
	function refuse(sentence, detail) {
		console.error("WebGPU: " + detail);
		Module["setStatus"](sentence);
		Module["setStatus"] = function () {};
	}

	// The order the WebGPU spec checks in: secure context, navigator.gpu, adapter, device.
	function acquire() {
		if (!window.isSecureContext) {
			return Promise.reject(["This page must be served over HTTPS to run.", "not a secure context"]);
		}
		if (!navigator.gpu) {
			return Promise.reject(["This browser doesn't support WebGPU. Try a recent Chrome or Edge.", "no navigator.gpu"]);
		}
		return navigator.gpu.requestAdapter({ powerPreference: "high-performance" }).then(function (adapter) {
			if (!adapter) {
				throw ["WebGPU is turned off or no GPU was found. Try a recent Chrome or Edge.", "requestAdapter gave none"];
			}
			var info = adapter.info || {};
			// For the image tests, which assert which adapter they drew on (the browser gives no vendor or device ID).
			Module["webgpuAdapterInfo"] = { vendor: info.vendor || "", architecture: info.architecture || "" };
			console.log("WebGPU adapter: " + [info.vendor, info.architecture, info.description].filter(Boolean).join(" "));
			// GPU time per pass (gfx::GpuTimer) where the browser offers it; it rounds the times to 100 us.
			var features = adapter.features.has("timestamp-query") ? ["timestamp-query"] : [];
			return adapter.requestDevice({ requiredFeatures: features }).catch(function (error) {
				throw ["Your GPU doesn't meet this game's needs. Try a recent Chrome or Edge on another device.",
					"requestDevice failed: " + error];
			});
		}).then(function (device) {
			// Counted for the image tests, which fail on any.
			Module["webgpuErrors"] = 0;
			device.onuncapturederror = function (event) {
				Module["webgpuErrors"]++;
				console.error("WebGPU error: " + event.error.message);
			};
			device.lost.then(function (lost) {
				if (lost.reason !== "destroyed") {
					console.error("WebGPU device lost: " + lost.message);
				}
			});
			return device;
		});
	}

	var device = acquire();
	device.catch(function () {}); // reported once main would start, below

	Module["preRun"] = [].concat(Module["preRun"] || [], function () {
		addRunDependency("webgpu-device");
		device.then(function (gpuDevice) {
			Module["webgpuDevice"] = gpuDevice;
			removeRunDependency("webgpu-device");
		}, function (reason) {
			if (Array.isArray(reason)) {
				refuse(reason[0], reason[1]);
			}
			else {
				refuse("This browser doesn't support WebGPU. Try a recent Chrome or Edge.", String(reason));
			}
		});
	});
})();
