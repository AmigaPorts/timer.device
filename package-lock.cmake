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
# Emu68 interrupt.library
CPMDeclarePackage(interrupt.library
  GIT_TAG 1fd55d40511ebc6ceea34322558a3e8b7814d20c
  GITHUB_REPOSITORY AmigaPorts/interrupt.library
  EXCLUDE_FROM_ALL YES
)
