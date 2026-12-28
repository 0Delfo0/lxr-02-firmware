#!/bin/sh
# Under the given directories, delete the ARM library variants this firmware does not link:
# everything beside thumb/v7e-m+dp.
find "$@" -type d -path '*/thumb/v7e-m+dp' -prune | while read -r keep; do
	thumb="$(dirname "$keep")"
	rm -rf "$(dirname "$thumb")/arm"
	find "$thumb" -mindepth 1 -maxdepth 1 ! -name 'v7e-m+dp' -exec rm -rf {} +
done
