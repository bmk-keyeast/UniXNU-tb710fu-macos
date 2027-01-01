#!/bin/bash
# Legacy launchd path. Without the native helper, do nothing and report failure.
# Explicit opt-in is required for control. Never restart an audio service.
set -eu
exec /usr/local/libexec/tb710fu-audiomxd-guard "$@"
