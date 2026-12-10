# SPDX-License-Identifier: Apache-2.0
if(CONFIG_EXAMPLES_PERFBENCH)
  nuttx_add_application(NAME perfbench
    PRIORITY 100 STACKSIZE ${CONFIG_DEFAULT_TASK_STACKSIZE}
    MODULE ${CONFIG_EXAMPLES_PERFBENCH} SRCS perfbench_main.c)
endif()
