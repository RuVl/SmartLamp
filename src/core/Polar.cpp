#include "Polar.h"

namespace core
{
    // Constant-initialised from the constexpr builder, so it is emitted as
    // data straight into the flash section: no copy in RAM, no constructor at
    // boot.
    alignas(4) const PolarTable kPolarTable FL_PROGMEM = makePolarTable();
}
