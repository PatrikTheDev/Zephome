// SPDX-License-Identifier: Apache-2.0
#include "app/matter_init.h"
#include "app/task_executor.h"

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app, CONFIG_CHIP_APP_LOG_LEVEL);

int main()
{
    CHIP_ERROR err = Nrf::Matter::PrepareServer();
    if (err == CHIP_NO_ERROR) {
        err = Nrf::Matter::StartServer();
    }
    if (err != CHIP_NO_ERROR) {
        LOG_ERR("Matter initialization failed: %" CHIP_ERROR_FORMAT, err.Format());
        return -1;
    }

    while (true) {
        Nrf::DispatchNextTask();
    }
}
