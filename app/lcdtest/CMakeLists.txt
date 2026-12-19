# SPDX-License-Identifier: Apache-2.0
if(CONFIG_EXAMPLES_LCDTEST)
  nuttx_add_application(NAME lcdtest
    PRIORITY 100 STACKSIZE ${CONFIG_DEFAULT_TASK_STACKSIZE}
    MODULE ${CONFIG_EXAMPLES_LCDTEST} SRCS lcdtest_main.c)
endif()
