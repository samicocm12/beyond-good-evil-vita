# clang (any recent one) for the display layer, with VitaSDK's headers
CLA=${CLANG:-clang++}; S=${VITASDK:-/usr/local/vitasdk}/arm-vita-eabi/include; ICI=$(cd "$(dirname "${BASH_SOURCE[0]}")" && (pwd -W 2>/dev/null || pwd))
CXX_V=$(ls $S/c++ | tail -1)
PX="--target=armv7a-none-eabihf -mthumb -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -fshort-enums -fno-pic -fno-pie -femulated-tls -D__vita__=1 -DVITA -DWITH_MMX -nostdinc++ -isystem $S/c++/$CXX_V -isystem $S/c++/$CXX_V/arm-vita-eabi -isystem $S -ffp-contract=off -fno-math-errno -fno-exceptions -fno-asynchronous-unwind-tables -fno-unwind-tables -ffunction-sections -fdata-sections -std=gnu++17 -fno-slp-vectorize -w -I$ICI/include -I$ICI/src -DNFSU_VERSION='\"0.0.1\"'"
