// wasm_abort.js — injected before the WASM module via --pre-js.
//
// Emscripten calls Module.onAbort(msg) just before the process terminates with abort().
// Without this hook, a bare "Aborted(native code called abort())" appears in the console
// with only stripped WASM function offsets in the stack — no context about *why* it aborted.
//
// This hook:
//   1. Logs the Emscripten abort message (e.g. "Assertion failed" text from Flecs).
//   2. Captures a JavaScript stack trace so you can see which JS frame triggered the abort
//      (typically the emscripten abort() thunk → __abort_js → the offending C++ function).
//
// A build also dies on a wasm trap ("memory access out of bounds"), which reaches no hook, only the page's uncaught
// errors. After either, the page's status line tells the player the game has stopped (showCrash).
//
// Note: WASM function frames still show as $funcNNNN in release builds. Build with
// cmake --build --preset wasm-debug to get named frames.

// Says so in place of the game, whose frozen image would show through. A message that already took the game's place (an
// unsupported device, a GPU that didn't come back) made setStatus do nothing, so it stays; so does this one.
function showCrash() {
	ABORT = true; // a trap in an event handler leaves the main loop running on a broken game: stop it, as abort() does
	Module["canvas"].style.visibility = "hidden";
	Module["setStatus"]("The game has stopped working. Reload the page to start it again.");
	Module["setStatus"] = function () {};
}

// Only a wasm trap: other scripts' errors and a refused pointer lock don't stop the game. The browser still logs it.
window.addEventListener("error", function (event) {
	if (event.error instanceof WebAssembly.RuntimeError) {
		showCrash();
	}
});
window.addEventListener("unhandledrejection", function (event) {
	if (event.reason instanceof WebAssembly.RuntimeError) {
		showCrash(); // main starts from a promise
	}
});

Module["onAbort"] = function (msg) {
	// Capture a JS stack so we can see the abort call site.
	var jsStack = new Error("Abort triggered here").stack || "(stack unavailable)";
	console.error("[wasm] Abort message : " + msg);
	console.error("[wasm] JavaScript stack:\n" + jsStack);
	showCrash();
};
