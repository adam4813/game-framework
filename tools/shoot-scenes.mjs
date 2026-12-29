// Screenshots of every scene of every game, on Windows desktop and in Chrome, to compare how two commits draw. The
// Chrome run reaches scenes by clicking through the UI, so it also covers scene switching on web, where there is no
// Flecs REST API.
//
//   node tools/shoot-scenes.mjs desktop [game...]        shots from the desktop build
//   node tools/shoot-scenes.mjs chrome  [game...]        shots from the wasm build
//   node tools/shoot-scenes.mjs probe <game> [btn...]    scenes and button centers of the desktop game after clicking
//                                                        the named buttons (key:<KeyCode> presses a key), to update GAMES
//
// Run from the repo root. Output: .scratch/scene-shots/<short sha>/{desktop,chrome}/<game>-<shot>.png, and in Chrome a
// .console.log beside each. The sha is HEAD's, so build that commit first.
//
// Environment: SHOTS_DESKTOP_BUILD (default build/desktop-test), SHOTS_WASM_BUILD (default build/wasm), SHOTS_OUT (the
// output folder), SHOTS_PARALLEL (Sandbox shots at a time, default 3), CHROME (the browser's path).
//
// Every shot starts from a fresh launch (desktop) or a fresh page load (Chrome) and follows the same route, so both
// builds reach a scene the same way. A shot is taken SETTLE_MS after the route ends. Nothing is paused: the REST pause
// opens each game's pause modal. Animated scenes therefore differ by timing between runs: compare their structure, not
// their pixels.
import { spawn, execFileSync } from "node:child_process";
import { createServer } from "node:http";
import { existsSync, readFileSync, renameSync, writeFileSync, mkdirSync, mkdtempSync, rmSync } from "node:fs";
import { createRequire } from "node:module";
import { tmpdir } from "node:os";
import { extname, join, normalize, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const require = createRequire(import.meta.url);
const { connect } = require("./flecs-api.js");
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const DESKTOP_BUILD = process.env.SHOTS_DESKTOP_BUILD ?? "build/desktop-test";
const WASM_BUILD = process.env.SHOTS_WASM_BUILD ?? "build/wasm";
const SETTLE_MS = 4000;
const LOAD_MS = 6000; // from launch / navigation to the first route step
const WIDTH = 1280, HEIGHT = 720;

// A route step is one of:
//   ["button", name, x, y]  desktop: fire the named UI button over REST; Chrome: left click at window pixel x,y (from probe)
//   ["key", name]           a KeyCode name (desktop KeyOverride; Chrome key event, see KEYS)
//   ["wait", ms]
// `panel`: the shot shows the system stats panel, so a second -nopanel shot is taken after F4 hides it.
const GAMES = {
	sandbox: {
		exe: "sandbox.exe", page: "sandbox.html",
		shots: [
			{ name: "title", scene: "Title", route: [], panel: true },
			{ name: "cube", scene: "Cube", route: [["button", "PlayCubeButton", 510, 368]], panel: true },
			{ name: "tilemap", scene: "Tilemap", route: [["button", "PlayTilemapButton", 770, 368]], panel: true },
			{ name: "noise", scene: "Noise", route: [["button", "NoiseDemoButton", 640, 292]], panel: true },
			{ name: "synth", scene: "Synth", route: [["button", "SynthDemoButton", 870, 292]] },
			{ name: "translucent", scene: "Translucent", route: [["button", "TranslucentDemoButton", 410, 292]] },
			{ name: "lights", scene: "Lights", route: [["button", "ManyLightsButton", 410, 434]] },
			{ name: "raycast", scene: "Raycast", route: [["button", "RaycastDemoButton", 870, 434]] },
			{ name: "shadows", scene: "Shadows", route: [["button", "ShadowsDemoButton", 410, 490]] },
		],
	},
	crabnado: {
		exe: "crabnado.exe", page: "crabnado.html",
		shots: [
			{ name: "title", scene: "Title", route: [] },
			{ name: "arena", scene: "Arena", // Skip does nothing until the story comic has started, a moment after Play.
			route: [["button", "PlayButton", 528, 590], ["wait", 3000], ["button", "SkipButton", 94, 683]] },
		],
	},
	football: {
		exe: "football.exe", page: "football.html",
		shots: [
			{ name: "title", scene: "Title", route: [] },
			{ name: "football", scene: "Football", route: [["button", "PlayButton", 640, 400]] },
		],
	},
	farm: {
		exe: "farm.exe", page: "farm.html",
		shots: [
			{ name: "title", scene: "FarmTitle", route: [] },
			// New Game into slot 1 opens the preview with seed 1337; Play enters that world.
			{ name: "worldgen-preview", scene: "WorldGenPreview", route: [["button", "NewGameButton", 640, 366], ["button", "SlotSelect1", 756, 283]] },
			{ name: "world", scene: "FarmWorld", route: [["button", "NewGameButton", 640, 366], ["button", "SlotSelect1", 756, 283], ["button", "WorldGenPreviewPlayButton", 1116, 27]] },
		],
	},
	"signal-room": {
		exe: "signal_room.exe", page: "signal_room.html",
		shots: [
			{ name: "room", scene: "Room", route: [] },
			{ name: "room-shift", scene: "Room", route: [["key", "Space"]] },
		],
	},
};

const sha = execFileSync("git", ["rev-parse", "--short", "HEAD"], { encoding: "utf8" }).trim();
const outRoot = resolve(process.env.SHOTS_OUT ?? join(".scratch/scene-shots", sha));

// ---------- desktop ----------

// Saves sit next to the exe (saves/<name>.json). Move any aside for the run so every launch starts from no save.
function withCleanSaves(dir, fn) {
	const saves = join(dir, "saves"), aside = join(dir, "saves.shots-aside");
	const had = existsSync(saves);
	if (had) renameSync(saves, aside);
	const restore = () => {
		rmSync(saves, { recursive: true, force: true });
		if (had) renameSync(aside, saves);
	};
	return fn().finally(restore);
}

async function launchDesktop(game, port) {
	const dir = resolve(DESKTOP_BUILD, "games", game, "Release");
	const proc = spawn(join(dir, GAMES[game].exe), [], { cwd: dir, env: { ...process.env, FLECS_REST_PORT: String(port) }, stdio: "ignore" });
	const flecs = connect(`http://localhost:${port}`);
	await flecs.waitReady({ timeoutMs: 60000 });
	await sleep(LOAD_MS);
	return { proc, flecs };
}

async function stopDesktop(proc) {
	proc.kill();
	await new Promise((r) => (proc.exitCode !== null ? r() : proc.once("exit", r)));
}

function desktopShot(pid, out) {
	execFileSync("pwsh", ["-NoProfile", "-File", fileURLToPath(new URL("screenshot.ps1", import.meta.url)), "-Id", String(pid), "-Out", out], { stdio: "inherit" });
}

async function desktopStep(flecs, [kind, a]) {
	if (kind === "button") {
		const r = await flecs.click(a);
		if (!r.consumed) throw new Error(`button ${a} not consumed`);
		await sleep(1200);
	} else if (kind === "key") {
		await flecs.pressKeys([a], 150);
		await sleep(500);
	} else if (kind === "wait") {
		await sleep(a);
	}
}

async function activeScene(flecs) {
	return (await flecs.listScenes()).filter((s) => s.active).map((s) => s.scene).join(",");
}

// Runs fn over items, `n` at a time.
async function pool(items, n, fn) {
	const queue = [...items];
	await Promise.all(Array.from({ length: Math.min(n, queue.length) }, async () => {
		while (queue.length) await fn(queue.shift());
	}));
}
// Sandbox's routes write no saves, so its shots can overlap; the other games' (Farm's New Game) can't.
const PARALLEL = Number(process.env.SHOTS_PARALLEL ?? 3);
const overlap = (game) => (game === "sandbox" ? PARALLEL : 1);

let port = 27790; // shared by every lane
async function shootDesktop(games) {
	const outDir = join(outRoot, "desktop");
	mkdirSync(outDir, { recursive: true });
	for (const game of games) {
		await withCleanSaves(resolve(DESKTOP_BUILD, "games", game, "Release"), async () => {
			await pool(GAMES[game].shots, overlap(game), async (shot) => {
				const { proc, flecs } = await launchDesktop(game, ++port);
				try {
					for (const step of shot.route) await desktopStep(flecs, step);
					await sleep(SETTLE_MS);
					const active = await activeScene(flecs);
					if (active !== shot.scene) console.warn(`!! ${game}-${shot.name}: active scene ${active}, expected ${shot.scene}`);
					const base = join(outDir, `${game}-${shot.name}`);
					desktopShot(proc.pid, `${base}.png`);
					if (shot.panel) {
						await desktopStep(flecs, ["key", "F4"]);
						desktopShot(proc.pid, `${base}-nopanel.png`);
					}
				} finally {
					await stopDesktop(proc);
				}
			});
		});
	}
}

async function probe(game, buttons) {
	await withCleanSaves(resolve(DESKTOP_BUILD, "games", game, "Release"), async () => {
		const { proc, flecs } = await launchDesktop(game, 27789);
		try {
			for (const b of buttons) await desktopStep(flecs, b.startsWith("key:") ? ["key", b.slice(4)] : ["button", b]);
			console.log(JSON.stringify(await flecs.listScenes()));
			const res = await flecs.query("engine.ui.UIModule.Button, engine.ui.UIModule.UIRect", { entityIds: true, fullPaths: true, values: true });
			for (const r of res?.results ?? []) {
				const [button, { rect } = {}] = r.fields?.values ?? r.values ?? [];
				if (rect) console.log(`${(r.name ?? "#" + r.id).padEnd(40)} ${JSON.stringify(button?.label).padEnd(28)} center ${Math.round(rect.x + rect.w / 2)},${Math.round(rect.y + rect.h / 2)}`);
			}
		} finally {
			await stopDesktop(proc);
		}
	});
}

// ---------- chrome ----------

async function openChrome(dir) {
	const types = { ".html": "text/html", ".js": "text/javascript", ".wasm": "application/wasm" };
	const server = createServer((req, res) => {
		const path = normalize(decodeURIComponent(new URL(req.url, "http://x").pathname)).replace(/^([/\\])+/, "");
		let body;
		try { body = readFileSync(join(dir, path)); } catch { res.writeHead(404).end(); return; }
		res.writeHead(200, { "Content-Type": types[extname(path)] ?? "application/octet-stream", "Cache-Control": "no-store" }).end(body);
	}).listen(0, "127.0.0.1");
	await new Promise((r) => server.on("listening", r));
	const origin = `http://127.0.0.1:${server.address().port}`;

	const profile = mkdtempSync(join(tmpdir(), "scene-shots-chrome-"));
	const chrome = spawn(process.env.CHROME ?? "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", [
		"--headless=new", `--window-size=${WIDTH},${HEIGHT}`, "--no-first-run", "--no-default-browser-check",
		"--autoplay-policy=no-user-gesture-required", "--remote-debugging-port=0", `--user-data-dir=${profile}`, "about:blank"],
		{ stdio: ["ignore", "ignore", "pipe"] });
	// From the profile, not stderr: started from an elevated shell, Chrome relaunches itself unelevated and detached.
	let wsPort = "";
	for (let i = 0; i < 60 && !wsPort; ++i) {
		await sleep(250);
		try { wsPort = readFileSync(join(profile, "DevToolsActivePort"), "utf8").split(/\r?\n/)[0]; } catch { /* not yet */ }
	}
	if (!wsPort) throw new Error("no devtools port in " + profile);
	const port = wsPort;
	let target;
	for (let i = 0; i < 50 && !target; ++i) {
		target = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find((t) => t.type === "page");
		if (!target) await sleep(100);
	}
	const ws = new WebSocket(target.webSocketDebuggerUrl);
	await new Promise((r) => (ws.onopen = r));
	let id = 0;
	const pending = new Map();
	const log = [];
	ws.onmessage = (e) => {
		const m = JSON.parse(e.data);
		if (m.id) { pending.get(m.id)?.(m.result ?? { error: m.error }); pending.delete(m.id); }
		else if (m.method === "Runtime.consoleAPICalled") log.push(`[${m.params.type}] ` + m.params.args.map((a) => a.value ?? a.description).join(" "));
		else if (m.method === "Runtime.exceptionThrown") log.push("[exception] " + JSON.stringify(m.params.exceptionDetails).slice(0, 600));
	};
	const send = (method, params = {}) => new Promise((r) => { pending.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
	await send("Runtime.enable"); await send("Page.enable");
	await send("Emulation.setDeviceMetricsOverride", { width: WIDTH, height: HEIGHT, deviceScaleFactor: 1, mobile: false });
	const close = () => { ws.send(JSON.stringify({ id: 999999, method: "Browser.close" })); chrome.kill(); server.close(); setTimeout(() => { try { rmSync(profile, { recursive: true, force: true }); } catch { /* still in use */ } }, 1000); };
	const js = async (expression) => (await send("Runtime.evaluate", { expression, returnByValue: true })).result?.value;
	return { send, js, origin, log, close, browser: (await send("Browser.getVersion")).product };
}

// KeyCode name -> [DOM key, DOM code, Windows virtual key].
const KEYS = { F4: ["F4", "F4", 115], Escape: ["Escape", "Escape", 27], Enter: ["Enter", "Enter", 13], Space: [" ", "Space", 32] };
for (let d = 0; d <= 9; ++d) KEYS["Key" + d] = [String(d), "Digit" + d, 48 + d];

async function chromeStep(send, [kind, a, x, y]) {
	if (kind === "button") {
		await send("Input.dispatchMouseEvent", { type: "mouseMoved", x, y });
		await sleep(100);
		await send("Input.dispatchMouseEvent", { type: "mousePressed", x, y, button: "left", clickCount: 1 });
		await sleep(80);
		await send("Input.dispatchMouseEvent", { type: "mouseReleased", x, y, button: "left", clickCount: 1 });
		await sleep(80);
		// Park the pointer in a corner, as the desktop run has no pointer over the window.
		await send("Input.dispatchMouseEvent", { type: "mouseMoved", x: WIDTH - 1, y: HEIGHT - 1 });
		await sleep(1200);
	} else if (kind === "key") {
		const [key, code, vk] = KEYS[a] ?? [a, "Key" + a, a.charCodeAt(0)];
		const common = { key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk };
		await send("Input.dispatchKeyEvent", { type: "keyDown", ...common, text: key.length === 1 ? key : undefined });
		await sleep(150);
		await send("Input.dispatchKeyEvent", { type: "keyUp", ...common });
		await sleep(500);
	} else if (kind === "wait") {
		await sleep(a);
	}
}

// One Chrome per lane.
async function shootChrome(games) {
	for (const game of games) {
		const lanes = overlap(game);
		await Promise.all(Array.from({ length: lanes }, (_, lane) =>
			shootChromeLane([game], (i) => i % lanes === lane)));
	}
}

async function shootChromeLane(games, mine) {
	const outDir = join(outRoot, "chrome");
	mkdirSync(outDir, { recursive: true });
	const page = await openChrome(resolve(WASM_BUILD, "games"));
	console.log("browser: " + page.browser);
	const capture = async (file) => {
		const r = await page.send("Page.captureScreenshot", { format: "png" });
		writeFileSync(file, Buffer.from(r.data, "base64"));
		console.log(file);
	};
	try {
		for (const game of games) {
			for (const shot of GAMES[game].shots.filter((_, i) => mine(i))) {
				// A fresh origin per shot would need a new profile; clearing storage gives each shot no saves instead.
				await page.send("Storage.clearDataForOrigin", { origin: page.origin, storageTypes: "all" });
				page.log.length = 0;
				await page.send("Page.navigate", { url: `${page.origin}/${game}/Release/${GAMES[game].page}` });
				await sleep(LOAD_MS);
				for (const step of shot.route) await chromeStep(page.send, step);
				await sleep(SETTLE_MS);
				const base = join(outDir, `${game}-${shot.name}`);
				await capture(`${base}.png`);
				if (shot.panel) {
					await chromeStep(page.send, ["key", "F4"]);
					await capture(`${base}-nopanel.png`);
				}
				const canvas = await page.js(`(() => { const c = document.getElementById("canvas"); return c ? c.width + "x" + c.height : "none"; })()`);
				writeFileSync(`${base}.console.log`, `canvas ${canvas}\n` + page.log.join("\n") + "\n");
			}
		}
	} finally {
		page.close();
	}
}

const [mode, ...rest] = process.argv.slice(2);
const games = rest.length ? rest : Object.keys(GAMES);
// Sandbox (three shots at a time), beside two lanes of the other games.
const others = games.filter((g) => g !== "sandbox");
const lanes = [games.filter((g) => g === "sandbox"), others.filter((_, i) => i % 2 === 0), others.filter((_, i) => i % 2 === 1)];
if (mode === "desktop") await Promise.all(lanes.map(shootDesktop));
else if (mode === "chrome") await Promise.all(lanes.map(shootChrome));
else if (mode === "probe") await probe(rest[0], rest.slice(1));
else { console.log("usage: shoot-scenes.mjs desktop|chrome [game...] | probe <game> [button...]"); process.exit(2); }
process.exit(0);
