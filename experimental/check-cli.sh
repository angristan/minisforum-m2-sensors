#!/bin/sh
# Only unprivileged CLI validation. No port access or valid write invocation.
set -eu
[ "$(id -u)" != 0 ] || { printf 'run tests unprivileged\n' >&2; exit 1; }
exe=${1:?pass the path to the control executable}
"$exe" --help | grep -q 'PB19V1.14'
for mode in hold cpu aux restore unknown; do
    result=0
    "$exe" "$mode" >/dev/null 2>&1 || result=$?
    [ "$result" = 2 ] || exit 1
done
printf 'PASS: no implicit port access\n'
