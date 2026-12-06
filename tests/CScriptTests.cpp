// C scripting: reflection of a component struct, and glue that compiles for
// the desktop (bundled Zig/Clang) and the PS1 (bundled PSn00bSDK GCC).
#include "scripting/CScript.h"
#include "assets/AssetManager.h"
#include "mips/Bytecode.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using namespace MipsyncEngine;

namespace {
int g_failures = 0;
void Check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}
void Write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

const char* kSpinner = R"(#include <mipsync.h>

typedef struct Spinner Spinner;
static void Spinner_hidden(Spinner* self);
struct Spinner {
    MP_HEADER("Motion")
    float speed MP_RANGE(0, 360) MP_TOOLTIP("Degrees per second");
    MpVec3 axis;
    bool spinning;
    int bounces MP_MIN(-5) MP_READONLY;
    float move_speed MP_NAME("Pace") MP_ORDER(3);
    MpEntity target;
    MpAudioClip ding;
    float _angle;
    float shown MP_SHOW;
    float hiddenToo MP_HIDE;
    MpCoro blink;
};
static void Spinner_hidden(Spinner* self) { (void)self; }

MP_DEFAULTS(Spinner) = { .speed = 90, .axis = { 0, 1, -0.5f }, .spinning = true, .bounces = -3 };

void Spinner_start(Spinner* self) { (void)self; mp_log("start %s", mp_name(mp_self())); }
void Spinner_update(Spinner* self, float dt) {
    if (!self->spinning) return;
    mp_rotate(mp_self(), mp_scale(self->axis, self->speed * dt));
}
void Spinner_on_trigger_enter(Spinner* self, MpEntity other) { (void)self; mp_log("hit %s", mp_name(other)); }
void Spinner_toggle(Spinner* self) { self->spinning = !self->spinning; Spinner_hidden(self); }
void Spinner_helper(Spinner* self, int a, int b) { (void)self; (void)a; (void)b; }
)";

const Mips::CompiledField* Field(const Mips::CompiledModule& module, const std::string& name) {
    const int index = module.FindFieldIndex(name);
    return index >= 0 ? &module.fields[static_cast<size_t>(index)] : nullptr;
}
double Default(const Mips::CompiledModule& module, const std::string& name) {
    const auto* field = Field(module, name);
    return field ? module.numberConstants[field->defaultConstIndex] : NAN;
}
} // namespace

int main() {
    const CScript::Toolchain& toolchain = CScript::FindToolchain();
    Check(toolchain.Valid(), "bundled Zig and mipsync.h are found");
    if (!toolchain.Valid()) return 1;

    const fs::path dir = fs::temp_directory_path() / "mipsync-cscript-tests";
    fs::remove_all(dir);
    Write(dir / "Spinner.c", kSpinner);

    std::vector<std::string> errors;
    auto module = CScript::Reflect(dir / "Spinner.c", errors);
    for (const auto& error : errors) std::cerr << error << "\n";
    Check(module != nullptr && errors.empty(), "Spinner.c reflects without errors");
    if (!module) return 1;
    Check(module->language == Mips::ScriptLanguage::C && module->cScript, "module is a C script");
    Check(module->className == "Spinner", "class is named after the file");

    const auto* speed = Field(*module, "speed");
    Check(speed && speed->typeName == "float" && speed->inspector.hasRange &&
          speed->inspector.rangeMax == 360.0 && speed->inspector.tooltip == "Degrees per second" &&
          speed->inspector.header == "Motion", "speed: float with range, tooltip and header");
    Check(Default(*module, "speed") == 90.0, "speed default 90");
    Check(Field(*module, "axis.x") && Field(*module, "axis.y")->typeName == "Vector3.y",
          "MpVec3 becomes three Vector3 fields");
    Check(Default(*module, "axis.y") == 1.0 && Default(*module, "axis.z") == -0.5, "vector defaults");
    Check(Field(*module, "spinning") && Field(*module, "spinning")->valueKind == Mips::FieldValueKind::Bool &&
          Default(*module, "spinning") == 1.0, "bool field and default");
    Check(Default(*module, "bounces") == -3.0, "negative int default");
    Check(Field(*module, "bounces")->inspector.hasMin && Field(*module, "bounces")->inspector.minimum == -5.0 &&
          Field(*module, "bounces")->inspector.readOnly && Field(*module, "bounces")->inspector.displayName == "Bounces",
          "MP_MIN, MP_READONLY and an automatic label");
    Check(Field(*module, "move_speed")->inspector.displayName == "Pace" && Field(*module, "move_speed")->inspector.order == 3,
          "MP_NAME and MP_ORDER");
    Check(Field(*module, "target") && Field(*module, "target")->valueKind == Mips::FieldValueKind::EntityReference,
          "MpEntity is an object reference");
    Check(Field(*module, "ding") && Field(*module, "ding")->valueKind == Mips::FieldValueKind::AudioClip,
          "MpAudioClip is an audio field");
    Check(!Field(*module, "_angle") && !Field(*module, "hiddenToo") && !Field(*module, "blink"),
          "'_' fields, MP_HIDE and unsupported types stay runtime only");
    Check(Field(*module, "shown") != nullptr, "MP_SHOW exposes a field");

    auto method = [&](const std::string& name) { return module->FindMethod(name) != nullptr; };
    Check(method("Start") && method("Update") && method("OnTriggerEnter") && method("Toggle"),
          "events and button methods are found");
    Check(!method("Helper") && !method("Hidden"), "helpers and static functions are not events");

    // The desktop glue compiles and links into a script library.
    const std::string zig = PathUtf8::ToString(toolchain.zig);
    const std::string include = "-I" + PathUtf8::ToString(toolchain.includeDir);
    Write(dir / "Spinner.glue.c", CScript::GenerateGlue(*module, CScript::GlueTarget::Desktop));
    Write(dir / "registry.c",
          "#include <mipsync_glue.h>\nconst MpHostApi* mp__api;\nextern const MpGlueModule mp__module_Spinner;\n");
    auto desktop = CScript::RunProcess({ zig, "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", include, "-c",
                                         "-o", PathUtf8::ToString(dir / "glue.o"),
                                         PathUtf8::ToString(dir / "Spinner.glue.c") });
    Check(desktop.exitCode == 0, "desktop glue compiles cleanly:\n" + desktop.output);

    // The PS1 glue compiles with the bundled PSn00bSDK GCC, when present.
    if (const char* sdk = std::getenv("MIPSYNC_PS1_SDK")) {
        const fs::path gcc = fs::path(sdk) / "bin" / "mipsel-none-elf-gcc";
        if (fs::exists(gcc)) {
            Write(dir / "Spinner.ps1.c", CScript::GenerateGlue(*module, CScript::GlueTarget::Ps1, 0, 3));
            auto ps1 = CScript::RunProcess({ PathUtf8::ToString(gcc), "-DMIPSYNC_PS1", "-O2", "-Wall", "-Wextra",
                                             "-Werror", "-ffreestanding", "-fno-builtin", "-msoft-float",
                                             "-march=r3000", "-mabi=32", "-G8", "-fno-pic", "-mno-abicalls",
                                             include, "-I" + (fs::path(sdk) / "include" / "libpsn00b").string(),
                                             "-c", "-o", PathUtf8::ToString(dir / "ps1.o"),
                                             PathUtf8::ToString(dir / "Spinner.ps1.c") });
            Check(ps1.exitCode == 0, "PS1 glue compiles cleanly:\n" + ps1.output);
        }
    }

    // Mistakes are reported with the file and line.
    Write(dir / "Broken.c", "#include <mipsync.h>\ntypedef struct { float a; } Wrong;\n");
    errors.clear();
    Check(!CScript::Reflect(dir / "Broken.c", errors) && !errors.empty() &&
          errors[0].find("typedef struct") != std::string::npos, "a missing component struct is explained");
    Write(dir / "Syntax.c", "#include <mipsync.h>\ntypedef struct { float a; } Syntax;\nvoid Syntax_start(Syntax* s) { s->a = missing_name; }\n");
    errors.clear();
    Check(!CScript::Reflect(dir / "Syntax.c", errors) && !errors.empty() &&
          errors[0].find("Syntax.c:3:") != std::string::npos,
          "compiler errors keep file:line: " + (errors.empty() ? std::string() : errors[0]));
    Write(dir / "Events.c", "#include <mipsync.h>\ntypedef struct { float a; } Events;\n"
                            "void Events_update(Events* self, int frames) { (void)self; (void)frames; }\n");
    errors.clear();
    Check(!CScript::Reflect(dir / "Events.c", errors) && !errors.empty() &&
          errors[0].find("float dt") != std::string::npos, "a wrong event signature is explained");

    Check(CScript::MethodNameFromSuffix("on_trigger_enter") == "OnTriggerEnter" &&
          CScript::MethodNameFromSuffix("Update") == "Update", "snake_case maps to PascalCase");

    // mipsync_host_ids.h matches the engine's built-in function numbers.
    {
        std::ifstream in(toolchain.includeDir / "mipsync_host_ids.h");
        std::stringstream ids;
        ids << in.rdbuf();
        const std::string text = ids.str();
        size_t expected = 0, entries = 0;
        for (size_t at = text.find("\n    MP_HF_"); at != std::string::npos; at = text.find("\n    MP_HF_", at + 1)) ++entries;
        auto upper = [](std::string name) {
            for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return name;
        };
#define MIPSYNC_TEST_HOST_ID(up, cpp, id)                                                                \
        ++expected;                                                                                      \
        Check(text.find("MP_HF_" + upper(#cpp) + " = " #id ",") != std::string::npos,                   \
              "mipsync_host_ids.h has MP_HF_" + upper(#cpp) + " = " #id);
        MIPSYNC_HOST_FUNC_LIST(MIPSYNC_TEST_HOST_ID)
#undef MIPSYNC_TEST_HOST_ID
        Check(entries == expected, "mipsync_host_ids.h lists every built-in and nothing else");
    }

    if (g_failures == 0) std::cout << "C script tests passed\n";
    return g_failures == 0 ? 0 : 1;
}
