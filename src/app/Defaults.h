#pragma once

namespace app
{
    // Brings saved effect settings up to defaults that have changed since they
    // were saved. Once per set of changes; call it after storage().begin().
    void refreshDefaults();
}
