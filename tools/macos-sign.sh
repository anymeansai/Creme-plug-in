#!/bin/bash
# Developer ID signing and Apple notarisation for the macOS build (GitHub Actions).
#
#   macos-sign.sh setup                 import the certificates into a temporary keychain and write
#                                       the notary key; prints signed=true|false to $GITHUB_OUTPUT
#   macos-sign.sh sign <bundle>...      sign plug-in bundles (hardened runtime, secure timestamp)
#   macos-sign.sh notarize <file>       submit a .zip or .pkg to Apple and wait for "Accepted"
#   macos-sign.sh staple <path>...      staple the notarisation ticket and check it
#   macos-sign.sh cleanup               delete the keychain and every decoded key file
#
# setup reads these repository secrets from the environment (never printed):
#   MACOS_APP_CERT_P12_BASE64, MACOS_INSTALLER_CERT_P12_BASE64, MACOS_CERT_P12_PASSWORD,
#   ASC_API_KEY_ID, ASC_API_ISSUER_ID, ASC_API_KEY_P8_BASE64
# If any is missing, setup names the missing ones, prints signed=false and the build carries on
# with the unsigned (ad hoc) packages as before.
set -euo pipefail

APP_IDENTITY="Developer ID Application: SELFIAT LLC (2UX2878V62)"
INSTALLER_IDENTITY="Developer ID Installer: SELFIAT LLC (2UX2878V62)"
TEAM_ID="2UX2878V62"

work="${RUNNER_TEMP:-/tmp}/creme-signing"
keychain="$work/app-signing.keychain-db"
notary_key="$work/AuthKey.p8"

output() { if [ -n "${GITHUB_OUTPUT:-}" ]; then echo "$1" >> "$GITHUB_OUTPUT"; fi; }

decode() # <secret name> <destination>: base64 from the named variable, nothing echoed
{
    local name="$1" destination="$2"
    if ! printf '%s' "${!name}" | base64 --decode > "$destination" 2> /dev/null || [ ! -s "$destination" ]; then
        echo "::error::The secret $name could not be decoded from base64. Ask Nova to upload it again."
        return 1
    fi
}

setup()
{
    local missing=()
    for name in MACOS_APP_CERT_P12_BASE64 MACOS_INSTALLER_CERT_P12_BASE64 MACOS_CERT_P12_PASSWORD \
                ASC_API_KEY_ID ASC_API_ISSUER_ID ASC_API_KEY_P8_BASE64; do
        if [ -z "${!name:-}" ]; then missing+=("$name"); fi
    done

    if [ "${#missing[@]}" -gt 0 ]; then
        echo "::warning::Not signing or notarising: these repository secrets are missing or empty: ${missing[*]}. Ask Nova to add them to this repository (Settings > Secrets and variables > Actions). The macOS downloads are built unsigned, as before."
        output "signed=false"
        return 0
    fi

    rm -rf "$work"
    mkdir -p "$work"
    chmod 700 "$work"

    local password
    password="$(uuidgen)"
    security create-keychain -p "$password" "$keychain"
    security set-keychain-settings -lut 21600 "$keychain"
    security unlock-keychain -p "$password" "$keychain"

    decode MACOS_APP_CERT_P12_BASE64 "$work/app.p12"
    decode MACOS_INSTALLER_CERT_P12_BASE64 "$work/installer.p12"
    for p12 in app installer; do
        if ! security import "$work/$p12.p12" -P "$MACOS_CERT_P12_PASSWORD" -A -t cert -f pkcs12 -k "$keychain" > /dev/null; then
            echo "::error::Importing the $p12 certificate failed: MACOS_CERT_P12_PASSWORD may not match, or the .p12 is damaged. Ask Nova to check both."
            return 1
        fi
    done
    rm -f "$work/app.p12" "$work/installer.p12"

    security list-keychains -d user -s "$keychain" $(security list-keychains -d user | tr -d '"')
    security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$password" "$keychain" > /dev/null

    if ! security find-identity -v -p codesigning "$keychain" | grep -q "$APP_IDENTITY"; then
        echo "::error::The keychain has no valid \"$APP_IDENTITY\" identity: check MACOS_APP_CERT_P12_BASE64."
        return 1
    fi
    if ! security find-identity -v "$keychain" | grep -q "$INSTALLER_IDENTITY"; then
        echo "::error::The keychain has no valid \"$INSTALLER_IDENTITY\" identity: check MACOS_INSTALLER_CERT_P12_BASE64."
        return 1
    fi

    decode ASC_API_KEY_P8_BASE64 "$notary_key"
    chmod 600 "$notary_key"

    echo "Signing identities imported for team $TEAM_ID."
    output "signed=true"
}

sign()
{
    for bundle in "$@"; do
        codesign --force --options runtime --timestamp --sign "$APP_IDENTITY" --keychain "$keychain" "$bundle"
        codesign --verify --strict --verbose=2 "$bundle"
    done
}

notarize()
{
    local file="$1" result status id
    result="$(xcrun notarytool submit "$file" --key "$notary_key" --key-id "$ASC_API_KEY_ID" \
                --issuer "$ASC_API_ISSUER_ID" --wait --timeout 45m --output-format json)" || true
    status="$(printf '%s' "$result" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("status",""))' 2> /dev/null || true)"
    id="$(printf '%s' "$result" | python3 -c 'import json,sys; print(json.load(sys.stdin).get("id",""))' 2> /dev/null || true)"
    echo "Notarisation of $(basename "$file"): ${status:-no answer} (submission ${id:-unknown})"

    if [ "$status" != "Accepted" ]; then
        printf '%s\n' "$result"
        if [ -n "$id" ]; then
            xcrun notarytool log "$id" --key "$notary_key" --key-id "$ASC_API_KEY_ID" --issuer "$ASC_API_ISSUER_ID" || true
        fi
        echo "::error::Apple did not accept $(basename "$file") for notarisation (status: ${status:-none}). If the message is about the API key's role or permissions, tell Nova: she can issue the key with a higher role."
        return 1
    fi
}

staple()
{
    for path in "$@"; do
        xcrun stapler staple "$path"
        xcrun stapler validate "$path"
    done
}

cleanup()
{
    if [ -f "$keychain" ]; then
        security delete-keychain "$keychain" || true
    fi
    rm -rf "$work"
}

command="${1:-}"
shift || true
case "$command" in
    setup)    setup ;;
    sign)     sign "$@" ;;
    notarize) notarize "$@" ;;
    staple)   staple "$@" ;;
    cleanup)  cleanup ;;
    *)        echo "usage: $0 setup|sign|notarize|staple|cleanup" >&2; exit 2 ;;
esac
