# BK7258 DevKit board sources
#
# The `board` library itself is created by boards/CMakeLists.txt
# (nuttx_add_kernel_library(board dummy.c)), so here we only add our
# sources to that existing target.

target_sources(board PRIVATE board_boot.c)
if(CONFIG_BK7258_LCD)
  target_sources(board PRIVATE bk7258_gc9d01.c)
endif()

if(CONFIG_BK7258_CAMERA)
  target_sources(board PRIVATE bk7258_camera.c)
endif()

if(CONFIG_ARCH_BOARD_BK7258_DEVKIT)
  target_sources(board PRIVATE factory_shell.c bk7258_keys.c)
  set_property(GLOBAL PROPERTY LD_SCRIPT "${NUTTX_BOARD_DIR}/scripts/bk7258_flash.ld")
endif()
