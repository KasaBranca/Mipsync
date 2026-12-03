#pragma once
#include "Mui.h"
#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace MipsyncEngine {
class Scene;

namespace MuiScene {

struct ApplyResult {
    uint32_t rootId = 0;
    size_t entities = 0;
    bool created = false;
    std::string controller; // generated script for bindings and hidden elements, if any
};

struct ApplyOptions {
    /// Build a throwaway copy for ui.preview: no onClick checks, no controller;
    /// elements hidden at start stay hidden unless showHidden is set.
    bool preview = false;
    bool showHidden = false;
    /// Where to find the scripts named by the file, when building into another scene.
    Scene* scriptScene = nullptr;
    /// Field values to show instead of the scene's, keyed "Class.field".
    std::map<std::string, double> values;
};

/// Replace (or create) the UI generated from `source` (project-relative .mui).
/// Entity IDs are kept for elements whose path in the file is unchanged.
/// Nothing in the scene changes when an onClick target cannot be resolved.
bool Apply(Scene& scene, const std::string& source, const Mui::Document& document,
           const std::string& hash, ApplyResult& result, std::string& error,
           const ApplyOptions& options = {});

/// Regenerate documents whose source file changed. `beforeChange` runs once,
/// before the first scene mutation (the Editor records Undo there). Returns
/// messages for the console: one line per applied or rejected file.
std::vector<std::string> ReloadChanged(Scene& scene, const std::function<void()>& beforeChange);

} // namespace MuiScene
} // namespace MipsyncEngine
