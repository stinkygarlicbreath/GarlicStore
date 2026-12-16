#!/bin/sh
# Cross-compile Garlic Store for the Miyoo Mini / Mini Plus with OnionOS's toolchain image (GCC 8.3, glibc 2.28).
# Needs Docker. Output: package/GarlicStore/garlicstore
set -e
cd "$(dirname "$0")"
docker run --rm -v "$PWD":/work -w /work aemiii91/miyoomini-toolchain:latest \
  make miyoo CROSS_COMPILE=/opt/miyoomini-toolchain/bin/arm-linux-gnueabihf- SDL2_INCLUDE=third_party/SDL2-include
echo "Built package/GarlicStore/garlicstore"
