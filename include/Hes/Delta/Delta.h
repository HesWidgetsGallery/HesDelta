#pragma once

#include <Hes/Delta/Config.h>
#include <Hes/Delta/Export.h>
#include <Hes/Delta/Global.h>
#include <Hes/Delta/Version.h>
#include <Hes/Delta/Core/Error.h>
#include <Hes/Delta/Core/Limits.h>
#include <Hes/Delta/Core/Progress.h>
#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Format/PatchFormat.h>
#include <Hes/Delta/Format/PatchInspector.h>
#include <Hes/Delta/Safety/PathSanitizer.h>
#include <Hes/Delta/Safety/TreeHasher.h>

#if HES_DELTA_HAS_PATCH
    #include <Hes/Delta/Patch/PatchApplier.h>
#endif

#if HES_DELTA_HAS_DIFF
    #include <Hes/Delta/Diff/PatchGenerator.h>
#endif
