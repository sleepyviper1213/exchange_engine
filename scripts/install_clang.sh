#!/usr/bin/env bash
# Ubuntu 24.04 ships Clang 18, which defines __cpp_concepts as 201907, so
# libstdc++ 14 leaves <expected> empty under it. Clang 20 reports 202002.
set -euo pipefail

version="${1:-20}"

wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh
chmod +x /tmp/llvm.sh
sudo /tmp/llvm.sh "$version"
sudo apt-get install -y "clang-tidy-$version"

sudo update-alternatives --install /usr/bin/clang clang "/usr/bin/clang-$version" 200
sudo update-alternatives --install /usr/bin/clang++ clang++ "/usr/bin/clang++-$version" 200
sudo update-alternatives --install /usr/bin/clang-tidy clang-tidy "/usr/bin/clang-tidy-$version" 200
clang++ --version
