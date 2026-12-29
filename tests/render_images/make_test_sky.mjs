// Writes assets/textures/environment/test_sky.hdr beside it, the image tests' image for an Environment:
// node tests/render_images/make_test_sky.mjs
// Its four sides differ, so a turned or mirrored one shows: the sun ahead to the right, red to the left, green to the
// right, dark behind.
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const width = 64;
const height = 32;
const file = join(dirname(fileURLToPath(import.meta.url)), 'assets/textures/environment/test_sky.hdr');

const mix = (a, b, t) => a.map((v, i) => v + (b[i] - v) * t);
const radians = (degrees) => (degrees * Math.PI) / 180;

// Linear light from `turn` degrees right of ahead and `up` degrees above the horizon.
function light(turn, up) {
	const climb = Math.sin(radians(up));
	let color = up >= 0 ? mix([0.75, 0.8, 0.85], [0.12, 0.3, 0.8], Math.sqrt(climb)) : mix([0.3, 0.22, 0.15], [0.12, 0.08, 0.05], -climb);
	if (Math.abs(up) < 20 && Math.abs(turn + 90) < 25) color = [1.2, 0.08, 0.05];
	if (Math.abs(up) < 20 && Math.abs(turn - 90) < 25) color = [0.05, 0.8, 0.1];
	if (up > 0 && Math.abs(turn) > 135) color = mix(color, [0.02, 0.02, 0.05], 0.8);
	// The sun's edge is soft, since the cube map it is drawn into is smaller on the web and the goldens are shared.
	const sun = Math.max(1 - Math.hypot((turn - 40) * Math.cos(radians(up)), up - 35) / 20, 0) ** 2;
	return mix(color, [12, 10, 7], sun);
}

// RGBE: a shared exponent, and each channel's 8 bits of what is left.
function rgbe(color) {
	const exponent = Math.floor(Math.log2(Math.max(...color))) + 1;
	return [...color.map((v) => Math.floor((v / 2 ** exponent) * 256)), exponent + 128];
}

const pixels = [];
for (let y = 0; y < height; ++y) {
	for (let x = 0; x < width; ++x) {
		pixels.push(...rgbe(light(((x + 0.5) / width - 0.5) * 360, 90 - ((y + 0.5) / height) * 180)));
	}
}
mkdirSync(dirname(file), { recursive: true });
writeFileSync(file, Buffer.concat([
	Buffer.from(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${height} +X ${width}\n`),
	Buffer.from(pixels),
]));
