#include "SimTouch.h"

namespace hal
{
    namespace
    {
        Gesture g_next = Gesture::None;

        class SimButton final : public Button
        {
        public:
            void begin() override {}

            Gesture poll() override
            {
                const Gesture g = g_next;
                g_next = Gesture::None;
                return g;
            }
        };
    }

    void simTouch(Gesture g) { g_next = g; }

    Button& button()
    {
        static SimButton instance;
        return instance;
    }
}
