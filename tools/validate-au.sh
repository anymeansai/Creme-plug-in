#!/bin/bash
# Validates the Crème Audio Unit that is installed on this Mac with Apple's auval, the check
# Logic Pro runs before it loads an Audio Unit. Used by the build workflow; it can be run by
# hand too:  bash tools/validate-au.sh
set -uo pipefail

unit="aufx Crme Anym"   # type, subtype (PLUGIN_CODE) and manufacturer (PLUGIN_MANUFACTURER_CODE)

# The system keeps a registry of Audio Units. Restarting its registrar makes it look at the
# Components folders again; then wait until the unit is listed.
killall -9 AudioComponentRegistrar 2> /dev/null || true

listed=0
for attempt in $(seq 1 20); do
    # Taken whole before it is searched: a search that stops at the first match would cut
    # auval off in mid-list, and that counts as a failure.
    list=$(auval -a 2> /dev/null || true)

    if grep -q "$unit" <<< "$list"; then
        listed=1
        break
    fi
    sleep 3
done

if [ "$listed" -ne 1 ]; then
    echo "The Audio Unit ($unit) is not registered with the system." >&2
    tail -n 20 <<< "$list" >&2
    exit 1
fi

# shellcheck disable=SC2086
exec auval -v $unit
