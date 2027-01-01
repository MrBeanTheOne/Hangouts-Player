# Built inside Dolphin's own tree, so it gets the same switches: ../patches/0001 adds this folder there.
add_executable(hangouts-player-dolphin WIN32
  dolphin.cpp together.cpp ${PLAYER_ROOT}/shell/shell.cpp ${PLAYER_ROOT}/shell/lend.cpp ${PLAYER_ROOT}/shell/player.manifest player.rc)
target_include_directories(hangouts-player-dolphin PRIVATE ${PLAYER_ROOT}/shell ${PLAYER_ROOT}/build/generated)
target_link_libraries(hangouts-player-dolphin PRIVATE core uicommon cpp-optparse use_pch dbghelp SDL3::SDL3)
