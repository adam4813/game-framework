#!/usr/bin/env bash
# Writes the image tests' result (tests/render_images) to the job's step summary.
#   image-test-summary.sh <output dir>
# The tests write <output dir>/summary.md only when a golden fails: a table row per failure, naming its actual, golden
# and diff PNGs, which the job uploads as an artifact.
set -euo pipefail
dir=$1
summary=${GITHUB_STEP_SUMMARY:-/dev/stdout}

if [ ! -d "$dir" ]; then
	echo "### 🖼️ Image tests: didn't run" >> "$summary"
	exit 0
fi
if [ -f "$dir/summary.md" ]; then
	{
		echo "### 🖼️ Image tests: goldens differ"
		echo "Actual, golden and diff PNGs are in this job's \`render-images-*\` artifact."
		echo
		cat "$dir/summary.md"
		echo
	} >> "$summary"
else
	echo "### 🖼️ Image tests: every golden matched" >> "$summary"
fi
