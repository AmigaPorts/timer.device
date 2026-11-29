# timer.device

AmigaOS 3.x timer device for Emu68 on PCs. It provides all five timer units using
a 64-bit HPET discovered through `devicetree.resource`. Comparator interrupts use
`interrupt.library` 1.9 or later. Emu68 loads the device from its extension ROM.

## Building

Use the `m68k-amigaos` cross-toolchain with the AmigaOS SDK, CMake, Git, sfdc and xxd.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PWD/install" \
    -DM68K_CPU=custom -DM68K_FPU=custom -DM68K_CRT=custom
cmake --build build --parallel
cmake --build build --target install
```

The build produces `build/timer.device` and its ROM embedding header, `build/timer.device.h`.

## License

MPL-2.0. The register backend follows Intel’s [HPET specification, sections 2.3–2.4](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/software-developers-hpet-spec-1-0a.pdf).
