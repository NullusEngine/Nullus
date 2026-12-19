#pragma once
#include "CommonDef.h"
#if defined(NLS_SHARED_LIB)
    #if defined(NLS_MODELIMPORT_EXPORT)
        #define NLS_MODEL_IMPORT_API DLLEXPORT
    #else
        #define NLS_MODEL_IMPORT_API DLLIMPORT
    #endif
#else
    #define NLS_MODEL_IMPORT_API
#endif
