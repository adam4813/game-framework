#!/usr/bin/env node
/**
 * agent-worktree.js — create and tear down an agent's git worktree the same way every time.
 *
 * An agent that works beside others takes its own worktree. Two things leaked when that was done by hand:
 *   - clangd. Claude Code's clangd LSP runs with --background-index. Once a worktree has a build, clangd indexes
 *     every translation unit in it again (8 GB on 2026-11-30, for two worktrees). The index lives in the session's
 *     clangd, so removing the folder doesn't free it.
 *   - processes. A game, ctest or ninja started from the worktree outlived it and held its files open.
 *
 * Usage (from anywhere inside the repo):
 *   node tools/agent-worktree.js add <path> <branch> <base>    e.g. add ../pinball-fix-x fix/x origin/main
 *   node tools/agent-worktree.js remove <path> [--keep-clangd]
 *
 * add     git worktree add --no-track -b <branch> <path> <base>, then turns clangd's background index off in that
 *         worktree only: it appends `Index: Background: Skip` to its .clangd and marks the file skip-worktree, so
 *         the edit never shows in `git status` or a commit. clangd still serves the files the agent opens.
 * remove  stops every process whose executable or command line is inside <path>, stops this Claude session's
 *         clangd (Claude Code restarts it on the next request, without the worktree's index), then
 *         git worktree remove --force and git worktree prune. It refuses the main checkout.
 *
 * Exit code 0 when every step succeeded, 1 otherwise; each step prints one line.
 */
"use strict";

const { execFileSync } = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");

const isWindows = process.platform === "win32";

function git(args, cwd) {
	return execFileSync("git", args, { cwd, encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] }).trim();
}

function normalize(p) {
	const n = path.resolve(p).replace(/\\/g, "/").replace(/\/+$/, "");
	return isWindows ? n.toLowerCase() : n;
}

/** Every process as { pid, ppid, name, text } where text is the executable path plus command line. */
function listProcesses() {
	if (isWindows) {
		const script =
			"Get-CimInstance Win32_Process | Select-Object ProcessId,ParentProcessId,Name,ExecutablePath,CommandLine" +
			" | ConvertTo-Json -Compress";
		const out = execFileSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", script], {
			encoding: "utf8",
			maxBuffer: 64 * 1024 * 1024,
		});
		return JSON.parse(out).map((p) => ({
			pid: p.ProcessId,
			ppid: p.ParentProcessId,
			name: (p.Name || "").toLowerCase().replace(/\.exe$/, ""),
			text: `${p.ExecutablePath || ""} ${p.CommandLine || ""}`,
		}));
	}
	const out = execFileSync("ps", ["-A", "-o", "pid=,ppid=,args="], { encoding: "utf8", maxBuffer: 64 * 1024 * 1024 });
	return out
		.split("\n")
		.map((line) => line.trim().match(/^(\d+)\s+(\d+)\s+(.*)$/))
		.filter(Boolean)
		.map(([, pid, ppid, args]) => ({
			pid: Number(pid),
			ppid: Number(ppid),
			name: path.basename(args.split(/\s+/)[0]).toLowerCase(),
			text: args,
		}));
}

/** This process and its ancestors, nearest first. */
function ancestors(procs) {
	const byPid = new Map(procs.map((p) => [p.pid, p]));
	const chain = [];
	for (let p = byPid.get(process.pid); p && !chain.includes(p); p = byPid.get(p.ppid)) {
		chain.push(p);
	}
	return chain;
}

function stop(proc) {
	try {
		process.kill(proc.pid, isWindows ? undefined : "SIGTERM");
		return true;
	} catch {
		return false;
	}
}

function add([dir, branch, base]) {
	if (!dir || !branch || !base) {
		throw new Error("usage: add <path> <branch> <base>");
	}
	git(["worktree", "add", "--no-track", "-b", branch, dir, base]);
	console.log(`worktree: ${path.resolve(dir)} on ${branch} from ${base}`);

	const clangd = path.join(dir, ".clangd");
	if (!fs.existsSync(clangd)) {
		throw new Error(`${clangd} is missing; base the worktree on a commit that has the repo's .clangd`);
	}
	const existing = fs.readFileSync(clangd, "utf8");
	if (!/^Index:/m.test(existing)) {
		const sep = existing.endsWith("\n") ? "" : "\n";
		fs.writeFileSync(
			clangd,
			`${existing}${sep}\n# Added by tools/agent-worktree.js: no background index in an agent worktree.\nIndex:\n  Background: Skip\n`
		);
	}
	git(["update-index", "--skip-worktree", ".clangd"], dir);
	console.log("clangd: background index off in this worktree (.clangd edit hidden from git)");
}

function remove(args) {
	const dir = args.find((a) => !a.startsWith("--"));
	if (!dir) {
		throw new Error("usage: remove <path> [--keep-clangd]");
	}
	const target = normalize(dir);
	const mainCheckout = normalize(path.dirname(path.resolve(git(["rev-parse", "--path-format=absolute", "--git-common-dir"]))));
	if (target === mainCheckout) {
		throw new Error(`refusing to remove the main checkout ${mainCheckout}`);
	}
	const listed = git(["worktree", "list", "--porcelain"])
		.split("\n")
		.filter((l) => l.startsWith("worktree "))
		.map((l) => normalize(l.slice("worktree ".length)));
	const isWorktree = listed.includes(target);

	let ok = true;
	const procs = listProcesses();
	const mine = new Set(ancestors(procs).map((p) => p.pid));
	const inside = procs.filter((p) => !mine.has(p.pid) && contains(p.text, target));
	for (const p of inside) {
		const stopped = stop(p);
		ok &&= stopped;
		console.log(`process: ${stopped ? "stopped" : "could not stop"} ${p.name} ${p.pid}`);
	}
	if (inside.length === 0) {
		console.log("process: none running from the worktree");
	}

	if (!args.includes("--keep-clangd")) {
		const session = ancestors(procs).find((p) => p.name === "claude");
		const clangds = session ? procs.filter((p) => p.name === "clangd" && p.ppid === session.pid) : [];
		for (const p of clangds) {
			const stopped = stop(p);
			ok &&= stopped;
			console.log(`clangd: ${stopped ? "stopped" : "could not stop"} ${p.pid} (Claude Code restarts it on demand)`);
		}
		if (clangds.length === 0) {
			console.log(`clangd: ${session ? "none running for this session" : "not run from a Claude session, skipped"}`);
		}
	}

	if (isWorktree) {
		git(["worktree", "remove", "--force", dir]);
	}
	git(["worktree", "prune"]);
	if (fs.existsSync(dir)) {
		fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 500 });
	}
	const gone = !fs.existsSync(dir);
	ok &&= gone;
	console.log(`worktree: ${gone ? "removed" : "still present"} ${path.resolve(dir)}`);
	return ok;
}

function contains(text, target) {
	const t = text.replace(/\\/g, "/");
	return (isWindows ? t.toLowerCase() : t).includes(`${target}/`);
}

function main() {
	const [command, ...args] = process.argv.slice(2);
	try {
		if (command === "add") {
			add(args);
		} else if (command === "remove") {
			process.exitCode = remove(args) ? 0 : 1;
		} else {
			console.error("usage: agent-worktree.js add <path> <branch> <base> | remove <path> [--keep-clangd]");
			process.exitCode = 1;
		}
	} catch (err) {
		console.error(`agent-worktree: ${err.stderr ? String(err.stderr).trim() : err.message}`);
		process.exitCode = 1;
	}
}

main();
