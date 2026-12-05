// SPDX-License-Identifier: Apache-2.0
#include "app/matter_init.h"
#include "app/task_executor.h"

#ifdef CONFIG_ZEPHOME_MATTER_LIGHT
#include "light/matter_light.h"
#endif

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app, CONFIG_CHIP_APP_LOG_LEVEL);

namespace {

CHIP_ERROR PostServerInit()
{
#ifdef CONFIG_ZEPHOME_MATTER_LIGHT
    ReturnErrorOnFailure(zephome::matter::LightPostServerInit());
#endif
    return CHIP_NO_ERROR;
}

} // namespace

int main()
{
    CHIP_ERROR err = Nrf::Matter::PrepareServer(Nrf::Matter::InitData{ .mPostServerInitClbk = PostServerInit });
    if (err == CHIP_NO_ERROR) {
        err = Nrf::Matter::StartServer();
    }
    if (err != CHIP_NO_ERROR) {
        LOG_ERR("Matter initialization failed: %" CHIP_ERROR_FORMAT, err.Format());
        return -1;
    }

#ifdef CONFIG_ZEPHOME_MATTER_LIGHT
    zephome::matter::LightStart();
#endif

    while (true) {
        Nrf::DispatchNextTask();
    }
}
