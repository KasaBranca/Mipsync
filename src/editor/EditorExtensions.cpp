// SPDX-License-Identifier: MIT
#include "EditorExtensions.h"

namespace MipsyncEngine {

EditorExtensionHooks& GetEditorExtensionHooks() {
    static EditorExtensionHooks hooks;
    return hooks;
}

} // namespace MipsyncEngine
