#!/bin/sh
set -eu
sed -n 's/^#define RECORDILLA_VERSION "\([^"]*\)"/\1/p' "$(dirname "$0")/../src/app/version.h"
