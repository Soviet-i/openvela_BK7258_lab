# SPDX-License-Identifier: Apache-2.0
if(CONFIG_EXAMPLES_CAMTEST)
  nuttx_add_application(NAME camtest
    PRIORITY 100 STACKSIZE ${CONFIG_DEFAULT_TASK_STACKSIZE}
    MODULE ${CONFIG_EXAMPLES_CAMTEST} SRCS camtest_main.c)
endif()
