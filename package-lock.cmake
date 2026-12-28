# CPM Package Lock
# This file should be committed to version control

# CPMLicenses.cmake
CPMDeclarePackage(CPMLicenses.cmake
  VERSION 0.0.4
  GITHUB_REPOSITORY TheLartians/CPMLicenses.cmake
)
# Common CMake additions for Amiga
CPMDeclarePackage(CMakeAmigaCommon
  GIT_TAG 1.0.9
  GITHUB_REPOSITORY AmigaPorts/cmake-amiga-common-library
)
# Emu68 devicetree.resource
CPMDeclarePackage(devicetree.resource
  GIT_TAG 84fe330ef7a975407008ab3652f08fd4e96e0786
  GITHUB_REPOSITORY AmigaPorts/devicetree.resource
  EXCLUDE_FROM_ALL YES
)
# Emu68 apic.intc
CPMDeclarePackage(apic.intc
  GIT_TAG dc1d2fab0706d79d5cc81ef07f37d6071778a5cf
  GITHUB_REPOSITORY AmigaPorts/apic.intc
  EXCLUDE_FROM_ALL YES
)
# Common 68k and native OS4 SDK
CPMDeclarePackage(interrupt.library
  GIT_TAG 01f5dd6d43b49ecb69cca050bb4c5c57006b1389
  GITHUB_REPOSITORY AmigaPorts/interrupt.library
  EXCLUDE_FROM_ALL YES
)
