#!/usr/bin/env bash
# GCC 16 and Clang 22, the pair F:/redis builds with. Ubuntu 24.04's own GCC 13
# lacks std::is_implicit_lifetime and its Clang 18 defines __cpp_concepts too
# low for libstdc++ 14 to expose <expected>.
set -euo pipefail

sudo add-apt-repository -y ppa:ubuntu-toolchain-r/test
curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key |
    sudo tee /etc/apt/trusted.gpg.d/apt.llvm.org.asc >/dev/null
echo "deb https://apt.llvm.org/noble/ llvm-toolchain-noble-22 main" |
    sudo tee /etc/apt/sources.list.d/llvm.list
sudo apt-get update
sudo apt-get install -y g++-16 clang-22 clang-tidy-22

for t in clang clang++ clang-tidy; do
    sudo update-alternatives --install /usr/bin/$t $t /usr/bin/$t-22 200
    sudo update-alternatives --set $t /usr/bin/$t-22
done
sudo update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-16 200
sudo update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-16 200
sudo update-alternatives --set gcc /usr/bin/gcc-16
sudo update-alternatives --set g++ /usr/bin/g++-16
g++ --version | head -n 1
clang++ --version | head -n 1
