#include "loader_fixture_common.h"

/* Deliberately exports no lvmps_kernel_plugin_v1 symbol. */
int lvmps_loader_fixture_not_the_entry(void);
int lvmps_loader_fixture_not_the_entry(void)
{
    return 0;
}
