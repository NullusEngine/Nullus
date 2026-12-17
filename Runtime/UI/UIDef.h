#pragma once

#include <cstdint>
#include "CommonDef.h"

// Export macro for the UI target. A file compiled into NLS_UI uses this macro; there is no second carrier
// target anymore, so a dllimport definition here is always a build mistake rather than a split artifact.
#ifdef NLS_SHARED_LIB
    #ifdef NLS_UI_EXPORT
        #define NLS_UI_API DLLEXPORT
    #else
        #define NLS_UI_API DLLIMPORT
    #endif
#else
    #define NLS_UI_API
#endif