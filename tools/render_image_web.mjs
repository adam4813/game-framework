// Runs the wasm build of the image tests (render_image_test.html, tests/render_images/) in headless Chrome on its
// software WebGPU adapter, SwiftShader, and collects what they wrote: actual, golden and diff PNGs and summary.md.
//
//   node tools/render_image_web.mjs <build dir> <out dir> [--filter <gtest filter>] [--timeout <s>] [--headed] [<arg>...]
//
// Further arguments go to the tests, after the filter.
// <build dir> holds render_image_test.{html,js,wasm,data}. The page's console goes to stdout. Exits with the tests'
// exit code, or 3 when they never finished. CHROME names the browser (default: Chrome's usual Windows path).
import { spawn } from "node:child_process";
import { createServer } from "node:http";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, extname, join, normalize } from "node:path";

const argv = process.argv.slice(2);
const option = (name, fallback) => {
	const i = argv.indexOf(name);
	return i < 0 ? fallback : argv.splice(i, 2)[1];
};
const flag = (name) => {
	const i = argv.indexOf(name);
	return i >= 0 && argv.splice(i, 1).length > 0;
};
const filter = option("--filter", "");
const timeoutSeconds = Number(option("--timeout", "600"));
const headed = flag("--headed");
const [dir, outDir] = argv;
if (!dir || !outDir) {
	console.error("usage: node tools/render_image_web.mjs <build dir> <out dir> [--filter <gtest filter>] [--timeout <s>]");
	process.exit(2);
}
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

const types = { ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm" };
const server = createServer((request, response) => {
	const path = normalize(new URL(request.url, "http://x").pathname).replace(/^([/\\])+/, "");
	try {
		const body = readFileSync(join(dir, path));
		response.writeHead(200, { "Content-Type": types[extname(path)] ?? "application/octet-stream" }).end(body);
	} catch {
		response.writeHead(404).end();
	}
}).listen(0, "127.0.0.1");
await new Promise((resolve) => server.on("listening", resolve));

// SwiftShader is Chrome's software WebGPU adapter; --enable-unsafe-swiftshader keeps WebGL 2 (which the page checks
// for) on it too.
const profile = mkdtempSync(join(tmpdir(), "render-image-chrome-"));
const chrome = spawn(process.env.CHROME ?? "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", [
	...(headed ? [] : ["--headless=new"]), "--no-first-run", "--no-default-browser-check", "--remote-debugging-port=0",
	`--user-data-dir=${profile}`, "--enable-unsafe-webgpu", "--use-webgpu-adapter=swiftshader",
	"--enable-unsafe-swiftshader", "about:blank"], { stdio: ["ignore", "ignore", "pipe"] });
const finish = (code) => {
	chrome.kill();
	server.close();
	setTimeout(() => {
		rmSync(profile, { recursive: true, force: true });
		process.exit(code);
	}, 500);
};
const wsUrl = await new Promise((resolve, reject) => {
	let text = "";
	chrome.stderr.on("data", (data) => {
		text += data;
		const match = text.match(/ws:\/\/[^\s]+/);
		if (match) resolve(match[0]);
	});
	setTimeout(() => reject(new Error("Chrome gave no DevTools address: " + text)), 15000);
});
const port = new URL(wsUrl).port;

let target;
for (let i = 0; i < 50 && !target; ++i) {
	target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === "page");
	if (!target) await sleep(100);
}
const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve) => (ws.onopen = resolve));
let id = 0;
let exitCode = null;
const pending = new Map();
ws.onmessage = (event) => {
	const message = JSON.parse(event.data);
	if (message.id) {
		pending.get(message.id)?.(message.result ?? { error: message.error });
		pending.delete(message.id);
	}
	else if (message.method === "Runtime.consoleAPICalled") {
		const text = message.params.args.map((a) => a.value ?? a.description).join(" ");
		console.log(text);
		const exit = text.match(/^RENDER_TESTS_EXIT=(\d+)/);
		if (exit) exitCode = Number(exit[1]);
	}
	else if (message.method === "Runtime.exceptionThrown") {
		console.log("[exception] " + JSON.stringify(message.params.exceptionDetails).slice(0, 800));
	}
};
const send = (method, params = {}) => new Promise((resolve) => {
	pending.set(++id, resolve);
	ws.send(JSON.stringify({ id, method, params }));
});
const evaluate = async (expression) => {
	const result = await send("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true });
	return result.result?.value;
};

await send("Runtime.enable");
await send("Page.enable");
console.log("browser: " + (await send("Browser.getVersion")).product);
// The test's main reads its arguments from the query (tests/render_images/render_image_test.cpp).
const args = [...(filter ? [`--gtest_filter=${filter}`] : []), ...argv.slice(2)];
const query = args.length ? "?" + encodeURIComponent(args.join("&")) : "";
await send("Page.navigate", { url: `http://127.0.0.1:${server.address().port}/render_image_test.html${query}` });

// A summary.md left by an earlier run would list its failures as this run's.
rmSync(join(outDir, "summary.md"), { force: true });
const deadline = Date.now() + timeoutSeconds * 1000;
while (exitCode === null && Date.now() < deadline) {
	await sleep(500);
}
// Everything the tests wrote, read from the page's file system as base64, even after a timeout: what finished is kept.
const collect = async () => {
	const files = await evaluate(`(() => {
		const out = {};
		const walk = (path) => {
			for (const name of Module.FS.readdir(path)) {
				if (name === "." || name === "..") continue;
				const full = path + "/" + name;
				if (Module.FS.isDir(Module.FS.stat(full).mode)) walk(full);
				else {
					const bytes = Module.FS.readFile(full);
					let text = "";
					for (let i = 0; i < bytes.length; i += 0x8000) text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
					out[full] = btoa(text);
				}
			}
		};
		try { walk("/render_image_output"); } catch (e) {}
		return out;
	})()`) ?? {};
	for (const [path, data] of Object.entries(files)) {
		const local = join(outDir, path.replace(/^\/render_image_output\/?/, ""));
		mkdirSync(dirname(local), { recursive: true });
		writeFileSync(local, Buffer.from(data, "base64"));
	}
	return Object.keys(files).length;
};

if (exitCode === null) {
	console.log(`render_image_web: the tests didn't finish in ${timeoutSeconds} s`);
	console.log("page status: " + (await evaluate(`document.getElementById("status")?.textContent`)));
	console.log(`render_image_web: ${await collect()} files in ${outDir}`);
	finish(3);
}
else {
	console.log(`render_image_web: exit ${exitCode}, ${await collect()} files in ${outDir}`);
	finish(exitCode);
}
