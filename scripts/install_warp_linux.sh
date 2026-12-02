#!/bin/sh
# Fixed package-manager installer, invoked through the system authorization UI.
# Package source: https://pkg.cloudflareclient.com/
set -eu
test "$(id -u)" -eq 0 || { echo 'Administrator authorization is required.' >&2; exit 1; }
. /etc/os-release
case "${ID:-}:${VERSION_CODENAME:-}" in
    ubuntu:jammy|ubuntu:noble|ubuntu:resolute|debian:bookworm|debian:trixie) ;;
    *) echo 'Install Cloudflare WARP with your distribution package manager.' >&2; exit 1 ;;
esac
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y ca-certificates curl gnupg
warp_tmp=$(mktemp -d)
trap 'rm -rf "$warp_tmp"' EXIT HUP INT TERM
curl --fail --silent --show-error --location --max-time 60 https://pkg.cloudflareclient.com/pubkey.gpg -o "$warp_tmp/key"
gpg --batch --yes --dearmor --output "$warp_tmp/key.gpg" "$warp_tmp/key"
install -m 0644 "$warp_tmp/key.gpg" /usr/share/keyrings/cloudflare-warp-archive-keyring.gpg
printf 'deb [signed-by=/usr/share/keyrings/cloudflare-warp-archive-keyring.gpg] https://pkg.cloudflareclient.com/ %s main\n' "$VERSION_CODENAME" > /etc/apt/sources.list.d/cloudflare-client.list
apt-get update
apt-get install -y cloudflare-warp
systemctl enable --now warp-svc
command -v warp-cli
