#include "CScript.h"

#include "../assets/AssetManager.h"
#include "../core/RuntimePaths.h"

#define MIPSYNC_HOST_SIDE 1
#include "../../resources/scripting/include/mipsync_glue.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace MipsyncEngine::CScript {
namespace fs = std::filesystem;
using nlohmann::json;
using Mips::CompiledField;
using Mips::CompiledMethod;
using Mips::CompiledModule;
using Mips::CScriptField;
using Mips::CScriptInfo;
using Mips::CScriptMethod;
using Mips::FieldValueKind;

bool IsCScriptPath(const std::string& path) {
    if (path.size() < 2) return false;
    const std::string ext = path.substr(path.size() - 2);
    return ext == ".c" || ext == ".C";
}

// ── Toolchain ──────────────────────────────────────────────────────────────

namespace {

#ifdef _WIN32
constexpr const char* kZigName = "zig.exe";
#else
constexpr const char* kZigName = "zig";
#endif

bool IsFile(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

// The source tree, when the editor runs from a build directory inside or
// beside it (development); empty for installed editors.
std::vector<fs::path> DevelopmentRoots() {
    std::vector<fs::path> roots;
    fs::path dir = GetExeDirectory();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        if (IsFile(dir / "resources" / "scripting" / "include" / "mipsync.h")) roots.push_back(dir);
        const fs::path parent = dir.parent_path();
        if (parent == dir) break;
        dir = parent;
    }
    if (const char* source = std::getenv("MIPSYNC_SOURCE_DIR")) roots.insert(roots.begin(), source);
    return roots;
}

} // namespace

const Toolchain& FindToolchain() {
    static const Toolchain toolchain = [] {
        Toolchain t;
        const fs::path exeDir = GetExeDirectory();
        if (const char* zig = std::getenv("MIPSYNC_ZIG"); zig && IsFile(zig)) t.zig = zig;
        if (t.zig.empty() && IsFile(exeDir / "toolchain" / "zig" / kZigName))
            t.zig = exeDir / "toolchain" / "zig" / kZigName;
        const fs::path bundledInclude = GetBundledResourcesDirectory() / "scripting" / "include";
        if (IsFile(bundledInclude / "mipsync.h")) t.includeDir = bundledInclude;
        for (const fs::path& root : DevelopmentRoots()) {
            if (t.zig.empty() && IsFile(root / "third_party" / ".cache" / "zig" / kZigName))
                t.zig = root / "third_party" / ".cache" / "zig" / kZigName;
            if (t.includeDir.empty()) t.includeDir = root / "resources" / "scripting" / "include";
        }
        t.cacheDir = GetEngineSettingsDirectory() / "cache" / "zig";
        std::error_code ec;
        fs::create_directories(t.cacheDir, ec);
        return t;
    }();
    return toolchain;
}

// ── Processes ──────────────────────────────────────────────────────────────

ProcessResult RunProcess(const std::vector<std::string>& argv, const fs::path& workingDir) {
    ProcessResult result;
    if (argv.empty()) return result;
    const Toolchain& tc = FindToolchain();
    const fs::path outputPath = tc.cacheDir / ("out-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt");
#ifdef _WIN32
    std::wstring command;
    for (const std::string& arg : argv) {
        if (!command.empty()) command += L' ';
        command += L'"' + PathUtf8::FromString(arg).wstring() + L'"';
    }
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE out = CreateFileW(outputPath.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out;
    si.hStdError = out;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    const std::wstring dir = workingDir.wstring();
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                       dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        result.exitCode = static_cast<int>(code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
#else
    const int out = open(outputPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    std::vector<char*> args;
    for (const std::string& arg : argv) args.push_back(const_cast<char*>(arg.c_str()));
    args.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (out >= 0) {
        posix_spawn_file_actions_adddup2(&actions, out, STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, out, STDERR_FILENO);
    }
#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    if (!workingDir.empty()) posix_spawn_file_actions_addchdir_np(&actions, workingDir.c_str());
#if defined(__APPLE__)
#pragma clang diagnostic pop
#endif
    pid_t pid = -1;
    if (posix_spawn(&pid, args[0], &actions, nullptr, args.data(), environ) == 0) {
        int status = 0;
        if (waitpid(pid, &status, 0) >= 0)
            result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    posix_spawn_file_actions_destroy(&actions);
    if (out >= 0) close(out);
#endif
    std::ifstream in(outputPath, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    result.output = text.str();
    in.close();
    std::error_code ec;
    fs::remove(outputPath, ec);
    return result;
}

std::vector<std::string> CleanDiagnostics(const std::string& output, bool errorsOnly) {
    std::vector<std::string> lines;
    std::istringstream in(output);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // zig cc reports these for -fsyntax-only runs; they are not the user's.
        if (line.find("failed to rename") != std::string::npos ||
            line.find("argument unused during compilation") != std::string::npos)
            continue;
        const bool error = line.find("error:") != std::string::npos;
        const bool warning = line.find("warning:") != std::string::npos;
        if (errorsOnly ? error : (error || warning)) lines.push_back(line);
    }
    return lines;
}

// ── Reflection ─────────────────────────────────────────────────────────────

std::string MethodNameFromSuffix(const std::string& suffix) {
    std::string name;
    bool upper = true;
    for (char c : suffix) {
        if (c == '_') { upper = true; continue; }
        name += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        upper = false;
    }
    return name;
}

namespace {

struct ReflectCacheEntry {
    size_t contentHash = 0;
    std::shared_ptr<CompiledModule> module;
    std::vector<std::string> errors;
};
std::mutex g_cacheMutex;
std::map<std::string, ReflectCacheEntry> g_cache;

std::vector<json> ParseConcatenatedJson(const std::string& text) {
    std::vector<json> objects;
    size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
        if (pos >= text.size() || text[pos] != '{') {
            const size_t next = text.find("\n{", pos);
            if (next == std::string::npos) break;
            pos = next + 1;
            continue;
        }
        // Each top-level object ends at the matching brace; strings may hold braces.
        int depth = 0;
        bool inString = false, escape = false;
        size_t end = pos;
        for (; end < text.size(); ++end) {
            const char c = text[end];
            if (inString) {
                if (escape) escape = false;
                else if (c == '\\') escape = true;
                else if (c == '"') inString = false;
                continue;
            }
            if (c == '"') inString = true;
            else if (c == '{') ++depth;
            else if (c == '}' && --depth == 0) break;
        }
        if (end >= text.size()) break;
        try { objects.push_back(json::parse(text.begin() + static_cast<long>(pos),
                                            text.begin() + static_cast<long>(end) + 1)); }
        catch (...) {}
        pos = end + 1;
    }
    return objects;
}

std::string QualType(const json& node) {
    if (!node.contains("type")) return {};
    return node["type"].value("qualType", std::string{});
}
std::string DesugaredType(const json& node) {
    if (!node.contains("type")) return {};
    const json& type = node["type"];
    return type.value("desugaredQualType", type.value("qualType", std::string{}));
}

long LocOffset(const json& loc) {
    if (loc.contains("offset")) return loc["offset"].get<long>();
    if (loc.contains("expansionLoc") && loc["expansionLoc"].contains("offset"))
        return loc["expansionLoc"]["offset"].get<long>();
    if (loc.contains("spellingLoc") && loc["spellingLoc"].contains("offset"))
        return loc["spellingLoc"]["offset"].get<long>();
    return -1;
}

int LineOf(const std::string& source, long offset) {
    if (offset < 0) return 0;
    return 1 + static_cast<int>(std::count(source.begin(),
        source.begin() + std::min<long>(offset, static_cast<long>(source.size())), '\n'));
}

void CollectIds(const json& node, std::vector<std::string>& ids) {
    if (node.is_object()) {
        for (const char* key : { "decl", "ownedTagDecl" })
            if (node.contains(key) && node[key].is_object() && node[key].contains("id"))
                ids.push_back(node[key]["id"].get<std::string>());
        if (node.contains("inner")) for (const json& child : node["inner"]) CollectIds(child, ids);
        if (node.contains("type")) CollectIds(node["type"], ids);
    }
}

bool Evaluate(const json& node, double& out) {
    const std::string kind = node.value("kind", std::string{});
    const json* inner = node.contains("inner") && !node["inner"].empty() ? &node["inner"][0] : nullptr;
    try {
        if (kind == "FloatingLiteral" || kind == "IntegerLiteral" || kind == "CharacterLiteral") {
            const json& value = node["value"];
            out = value.is_string() ? std::stod(value.get<std::string>()) : value.get<double>();
            return true;
        }
    } catch (...) { return false; }
    if ((kind == "ImplicitCastExpr" || kind == "CStyleCastExpr" || kind == "ParenExpr" ||
         kind == "ConstantExpr") && inner)
        return Evaluate(*inner, out);
    if (kind == "UnaryOperator" && inner) {
        double v = 0;
        if (!Evaluate(*inner, v)) return false;
        const std::string op = node.value("opcode", std::string{});
        out = op == "-" ? -v : op == "!" ? (v == 0.0 ? 1.0 : 0.0) : v;
        return true;
    }
    if (kind == "BinaryOperator" && node.contains("inner") && node["inner"].size() == 2) {
        double a = 0, b = 0;
        if (!Evaluate(node["inner"][0], a) || !Evaluate(node["inner"][1], b)) return false;
        const std::string op = node.value("opcode", std::string{});
        if (op == "+") out = a + b;
        else if (op == "-") out = a - b;
        else if (op == "*") out = a * b;
        else if (op == "/") out = b != 0.0 ? a / b : 0.0;
        else return false;
        return true;
    }
    return false;
}

std::string TrimType(std::string type) {
    for (const char* prefix : { "const ", "volatile " })
        while (type.rfind(prefix, 0) == 0) type.erase(0, std::char_traits<char>::length(prefix));
    return type;
}

// float | int | bool | vec3 | entity | audio | prefab, or empty (runtime only).
std::string FieldKind(const std::string& qualType, const std::string& desugared) {
    const std::string type = TrimType(qualType);
    if (type.find('[') != std::string::npos || type.find('*') != std::string::npos) return {};
    if (type == "float" || type == "double") return "float";
    if (type == "bool" || type == "_Bool") return "bool";
    if (type == "MpVec3" || type == "struct MpVec3") return "vec3";
    if (type == "MpEntity" || type == "struct MpEntity") return "entity";
    if (type == "MpAudioClip" || type == "struct MpAudioClip") return "audio";
    if (type == "MpPrefab" || type == "struct MpPrefab") return "prefab";
    static const char* const kIntegers[] = {
        "int", "unsigned int", "unsigned", "signed int", "short", "unsigned short", "signed char",
        "unsigned char", "char", "long", "unsigned long", "int8_t", "uint8_t", "int16_t", "uint16_t",
        "int32_t", "uint32_t" };
    for (const char* integer : kIntegers) if (type == integer) return "int";
    const std::string base = TrimType(desugared);
    if (base.rfind("enum ", 0) == 0) return "int";
    for (const char* integer : kIntegers) if (base == integer) return "int";
    if (base == "float" || base == "double") return "float";
    return {};
}

// The declaration text around a field (from the previous ';' or '{' to the
// next ';' or ','), where its MP_* annotations are written.
std::string FieldDeclarationText(const std::string& source, long nameOffset) {
    if (nameOffset < 0 || nameOffset >= static_cast<long>(source.size())) return {};
    long begin = nameOffset;
    while (begin > 0 && source[begin - 1] != ';' && source[begin - 1] != '{' && source[begin - 1] != ',') --begin;
    long end = nameOffset;
    int depth = 0;
    for (; end < static_cast<long>(source.size()); ++end) {
        const char c = source[end];
        if (c == '(') ++depth;
        else if (c == ')') --depth;
        else if (depth == 0 && (c == ';' || c == ',')) break;
    }
    return source.substr(begin, end - begin);
}

std::string UnquoteC(const std::string& literal) {
    std::string text = literal;
    const size_t first = text.find('"'), last = text.rfind('"');
    if (first == std::string::npos || last <= first) return {};
    text = text.substr(first + 1, last - first - 1);
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            const char n = text[++i];
            out += n == 'n' ? '\n' : n == 't' ? '\t' : n;
        } else out += text[i];
    }
    return out;
}

std::string NiceFieldName(const std::string& name) {
    std::string out;
    bool upperNext = true;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            upperNext = true;
            continue;
        }
        if (std::isupper(static_cast<unsigned char>(c)) && i > 0 &&
            std::islower(static_cast<unsigned char>(name[i - 1])) && out.back() != ' ')
            out += ' ';
        out += upperNext ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        upperNext = false;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? name : out;
}

void ReadAnnotations(const std::string& text, Mips::InspectorAttributes& inspector, bool& hide, bool& show) {
    auto argument = [&](const char* macro) -> std::optional<std::string> {
        const std::string key = std::string(macro) + "(";
        const size_t at = text.find(key);
        if (at == std::string::npos) return std::nullopt;
        int depth = 1;
        size_t i = at + key.size();
        const size_t start = i;
        for (; i < text.size() && depth > 0; ++i) {
            if (text[i] == '(') ++depth;
            else if (text[i] == ')') --depth;
        }
        return text.substr(start, i - start - 1);
    };
    if (auto range = argument("MP_RANGE")) {
        const size_t comma = range->find(',');
        if (comma != std::string::npos) {
            try {
                inspector.rangeMin = std::stod(range->substr(0, comma));
                inspector.rangeMax = std::stod(range->substr(comma + 1));
                inspector.hasRange = true;
            } catch (...) {}
        }
    }
    if (auto tooltip = argument("MP_TOOLTIP")) inspector.tooltip = UnquoteC(*tooltip);
    if (auto header = argument("MP_HEADER")) inspector.header = UnquoteC(*header);
    if (auto name = argument("MP_NAME")) inspector.displayName = UnquoteC(*name);
    auto number = [&](const char* macro, double& out) {
        auto value = argument(macro);
        if (!value) return false;
        try { out = std::stod(*value); return true; } catch (...) { return false; }
    };
    inspector.hasMin = number("MP_MIN", inspector.minimum);
    number("MP_SPACE", inspector.space);
    double order = 0.0;
    if (number("MP_ORDER", order)) inspector.order = static_cast<int>(order);
    auto has = [&](const char* word) {
        size_t at = text.find(word);
        while (at != std::string::npos) {
            const size_t end = at + std::char_traits<char>::length(word);
            const bool startOk = at == 0 || !(std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_');
            const bool endOk = end >= text.size() || !(std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_');
            if (startOk && endOk) return true;
            at = text.find(word, end);
        }
        return false;
    };
    inspector.readOnly = has("MP_READONLY");
    hide = has("MP_HIDE");
    show = has("MP_SHOW");
}

std::shared_ptr<CompiledModule> ReflectUncached(const fs::path& sourcePath, const std::string& source,
                                                std::vector<std::string>& errors) {
    const Toolchain& tc = FindToolchain();
    const std::string file = PathUtf8::ToString(sourcePath);
    if (!tc.Valid()) {
        errors.push_back(file + ": the C compiler (Zig) bundled with Mipsync was not found; reinstall the editor");
        return nullptr;
    }
    const std::string typeName = PathUtf8::ToString(sourcePath.stem());
    ProcessResult run = RunProcess({
        PathUtf8::ToString(tc.zig), "cc", "-fsyntax-only", "-std=gnu11", "-DMIPSYNC_REFLECT=1",
        "-I" + PathUtf8::ToString(tc.includeDir), "-I" + PathUtf8::ToString(sourcePath.parent_path()),
        "-I" + PathUtf8::ToString(sourcePath.parent_path() / "lib"),
        "-Xclang", "-ast-dump=json", "-Xclang", "-ast-dump-filter=" + typeName, file },
        // zig leaves an empty a.out in its working directory: keep it in the cache.
        tc.cacheDir);
    // The AST goes to stdout and diagnostics to stderr; both land in `output`.
    std::vector<std::string> diagnostics = CleanDiagnostics(run.output, true);
    if (!diagnostics.empty()) {
        errors.insert(errors.end(), diagnostics.begin(), diagnostics.end());
        return nullptr;
    }
    const std::vector<json> decls = ParseConcatenatedJson(run.output);

    std::map<std::string, const json*> records;
    const json* typedefDecl = nullptr;
    const json* defaults = nullptr;
    std::vector<const json*> functions;
    for (const json& decl : decls) {
        const std::string kind = decl.value("kind", std::string{});
        const std::string name = decl.value("name", std::string{});
        if (kind == "RecordDecl" && decl.value("completeDefinition", false))
            records[decl.value("id", std::string{})] = &decl;
        else if (kind == "TypedefDecl" && name == typeName) typedefDecl = &decl;
        else if (kind == "VarDecl" && name == typeName + "__defaults") defaults = &decl;
        else if (kind == "FunctionDecl" && name.rfind(typeName + "_", 0) == 0 &&
                 name.rfind(typeName + "__", 0) != 0) functions.push_back(&decl);
    }
    const json* record = nullptr;
    for (const auto& [id, candidate] : records)
        if (candidate->value("name", std::string{}) == typeName) record = candidate;
    if (!record && typedefDecl) {
        std::vector<std::string> ids;
        CollectIds(*typedefDecl, ids);
        for (const std::string& id : ids)
            if (auto it = records.find(id); it != records.end()) { record = it->second; break; }
    }
    if (!record) {
        errors.push_back(file + ":1:1: error: define the component struct named after the file: "
                         "typedef struct { ... } " + typeName + ";");
        return nullptr;
    }

    auto module = std::make_shared<CompiledModule>();
    auto info = std::make_shared<CScriptInfo>();
    module->className = typeName;
    module->language = Mips::ScriptLanguage::C;
    info->typeName = typeName;
    info->sourcePath = file;
    info->hasDefaults = defaults != nullptr;

    // Defaults: the initializer list holds every member in declaration order.
    const json* initList = nullptr;
    if (defaults && defaults->contains("inner"))
        for (const json& child : (*defaults)["inner"])
            if (child.value("kind", std::string{}) == "InitListExpr") initList = &child;

    std::string layout = typeName + "{";
    size_t memberIndex = 0;
    for (const json& member : record->contains("inner") ? (*record)["inner"] : json::array()) {
        if (member.value("kind", std::string{}) != "FieldDecl") continue;
        const size_t index = memberIndex++;
        const std::string name = member.value("name", std::string{});
        const std::string qualType = QualType(member);
        layout += name + ":" + DesugaredType(member) + ";";
        const std::string kind = FieldKind(qualType, DesugaredType(member));
        const long nameOffset = member.contains("loc") ? LocOffset(member["loc"]) : -1;
        Mips::InspectorAttributes inspector;
        bool hide = false, show = false;
        ReadAnnotations(FieldDeclarationText(source, nameOffset), inspector, hide, show);
        const bool serialized = !kind.empty() && !hide && (name.empty() || name[0] != '_' || show);
        if (!serialized || name.empty()) continue;

        const json* initializer = initList && initList->contains("inner") &&
            index < (*initList)["inner"].size() ? &(*initList)["inner"][index] : nullptr;
        CScriptField field;
        field.name = name;
        field.cType = TrimType(qualType);
        field.kind = kind;
        field.moduleField = static_cast<int>(module->fields.size());
        auto addField = [&](const std::string& fieldName, const std::string& fieldType,
                            FieldValueKind valueKind, double defaultValue) {
            CompiledField cf;
            cf.inspector = inspector;
            cf.name = fieldName;
            cf.typeName = fieldType;
            cf.valueKind = valueKind;
            cf.isPublic = true;
            cf.defaultConstIndex = static_cast<uint16_t>(module->numberConstants.size());
            module->numberConstants.push_back(defaultValue);
            module->fields.push_back(std::move(cf));
        };
        // move_speed -> "Move Speed" unless MP_NAME gives a label.
        if (kind != "vec3" && inspector.displayName.empty()) inspector.displayName = NiceFieldName(name);
        if (kind == "vec3") {
            double axes[3] = { 0, 0, 0 };
            if (initializer && initializer->value("kind", std::string{}) == "InitListExpr" &&
                initializer->contains("inner"))
                for (size_t a = 0; a < 3 && a < (*initializer)["inner"].size(); ++a)
                    Evaluate((*initializer)["inner"][a], axes[a]);
            static const char* const kAxes[] = { "x", "y", "z" };
            for (int a = 0; a < 3; ++a) {
                addField(name + "." + kAxes[a], std::string("Vector3.") + kAxes[a], FieldValueKind::Number, axes[a]);
                if (a == 0) { inspector.header.clear(); inspector.space = 0; }
            }
        } else {
            double value = 0;
            if (initializer && (kind == "float" || kind == "int" || kind == "bool")) Evaluate(*initializer, value);
            if (kind == "float") addField(name, "float", FieldValueKind::Number, value);
            else if (kind == "int") addField(name, "int", FieldValueKind::Number, std::trunc(value));
            else if (kind == "bool") addField(name, "bool", FieldValueKind::Bool, value != 0.0 ? 1.0 : 0.0);
            else if (kind == "entity") addField(name, "Entity", FieldValueKind::EntityReference, 0.0);
            else if (kind == "audio") addField(name, "AudioClip", FieldValueKind::AudioClip, 0.0);
            else if (kind == "prefab") {
                addField(name, "Prefab", FieldValueKind::Prefab, 0.0);
                // The PS1 bakes spawnable copies; the build sizes them per field.
                Mips::PrefabRequirement requirement;
                requirement.fieldName = name;
                module->prefabRequirements.push_back(requirement);
            }
        }
        info->fields.push_back(std::move(field));
    }
    layout += "}";
    info->layout = layout;

    const std::string selfType = typeName + " *";
    for (const json* function : functions) {
        if (function->value("storageClass", std::string{}) == "static") continue;
        const std::string cName = function->value("name", std::string{});
        std::vector<std::string> params;
        if (function->contains("inner"))
            for (const json& child : (*function)["inner"])
                if (child.value("kind", std::string{}) == "ParmVarDecl") params.push_back(TrimType(QualType(child)));
        if (params.empty() || params[0] != selfType) continue;
        const std::string name = MethodNameFromSuffix(cName.substr(typeName.size() + 1));
        const std::string returnType = QualType(*function);
        const int line = function->contains("loc") ? LineOf(source, LocOffset((*function)["loc"])) : 0;
        auto fail = [&](const std::string& message) {
            errors.push_back(file + ":" + std::to_string(line) + ":1: error: " + cName + ": " + message);
        };
        if (returnType.rfind("void", 0) != 0) { fail("events return void"); continue; }
        const bool timed = name == "Update" || name == "LateUpdate";
        const bool contact = name == "OnCollisionEnter" || name == "OnCollisionExit" ||
                             name == "OnTriggerEnter" || name == "OnTriggerExit";
        if (params.size() > 2) {
            if (timed || contact) fail("takes at most two parameters");
            continue;
        }
        if (params.size() == 2) {
            if (timed && params[1] != "float") { fail("the second parameter is float dt"); continue; }
            if (contact && params[1] != "MpEntity") { fail("the second parameter is MpEntity other"); continue; }
            if (!timed && !contact) continue; // a helper, not an event
        }
        if (std::any_of(info->methods.begin(), info->methods.end(),
                        [&](const CScriptMethod& m) { return m.name == name; })) {
            fail("defined twice (" + name + ")");
            continue;
        }
        info->methods.push_back({ cName, name, static_cast<int>(params.size()) });
        CompiledMethod method;
        method.name = name;
        method.returnType = "void";
        method.isPublic = true;
        method.parameterCount = 0;
        module->methods.push_back(std::move(method));
    }
    if (!errors.empty()) return nullptr;
    module->cScript = info;
    return module;
}

} // namespace

std::shared_ptr<CompiledModule> Reflect(const fs::path& sourcePath, std::vector<std::string>& errors) {
    std::string source;
    {
        std::ifstream in(sourcePath, std::ios::binary);
        if (!in) {
            errors.push_back("C script not found: " + PathUtf8::ToString(sourcePath));
            return nullptr;
        }
        std::ostringstream text;
        text << in.rdbuf();
        source = text.str();
    }
    const std::string key = PathUtf8::ToString(sourcePath.lexically_normal());
    const size_t hash = std::hash<std::string>{}(source);
    {
        std::lock_guard lock(g_cacheMutex);
        if (auto it = g_cache.find(key); it != g_cache.end() && it->second.contentHash == hash) {
            errors.insert(errors.end(), it->second.errors.begin(), it->second.errors.end());
            return it->second.module;
        }
    }
    std::vector<std::string> found;
    auto module = ReflectUncached(sourcePath, source, found);
    {
        std::lock_guard lock(g_cacheMutex);
        g_cache[key] = { hash, module, found };
    }
    errors.insert(errors.end(), found.begin(), found.end());
    return module;
}

void ClearReflectionCache() {
    std::lock_guard lock(g_cacheMutex);
    g_cache.clear();
}

// ── Glue ───────────────────────────────────────────────────────────────────

namespace {

std::string CString(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') { out += "\\n"; continue; }
        out += c;
    }
    return out + "\"";
}

} // namespace

std::string GenerateGlue(const CompiledModule& module, GlueTarget target, size_t moduleIndex,
                         size_t ps1PoolCapacity) {
    (void)moduleIndex;
    const CScriptInfo& info = *module.cScript;
    const std::string& T = info.typeName;
    const bool ps1 = target == GlueTarget::Ps1;
    std::ostringstream out;
    out << "/* Generated by Mipsync from " << info.sourcePath << ". Do not edit. */\n"
        << "#include " << CString(info.sourcePath) << "\n"
        << "#include <mipsync_glue.h>\n\n";

    // Inspector values -> struct members.
    const std::string numbersType = ps1 ? "const int32_t*" : "const double*";
    auto number = [&](int index) {
        return ps1 ? "((float)n[" + std::to_string(index) + "] / 65536.0f)"
                   : "n[" + std::to_string(index) + "]";
    };
    out << "static void mp__fill_" << T << "(" << T << "* s, " << numbersType
        << " n, const char* const* t) {\n    (void)n; (void)t;\n";
    for (const CScriptField& field : info.fields) {
        const int i = field.moduleField;
        const std::string member = "s->" + field.name;
        if (field.kind == "float") out << "    " << member << " = (" << field.cType << ")" << number(i) << ";\n";
        else if (field.kind == "int")
            out << "    " << member << " = (" << field.cType << ")"
                << (ps1 ? "(n[" + std::to_string(i) + "] / 65536)" : "n[" + std::to_string(i) + "]") << ";\n";
        else if (field.kind == "bool") out << "    " << member << " = n[" << i << "] != 0;\n";
        else if (field.kind == "vec3")
            out << "    " << member << ".x = (float)" << number(i) << "; " << member << ".y = (float)"
                << number(i + 1) << "; " << member << ".z = (float)" << number(i + 2) << ";\n";
        else if (field.kind == "entity")
            out << "    " << member << ".handle = (uint32_t)"
                << (ps1 ? "(n[" + std::to_string(i) + "] / 65536)" : "n[" + std::to_string(i) + "]") << ";\n";
        else if (field.kind == "audio" || field.kind == "prefab")
            out << "    " << member << ".path = t && t[" << i << "] && t[" << i << "][0] ? t[" << i << "] : 0;\n";
    }
    out << "}\n";
    out << "static void mp__init_" << T << "(void* self, " << numbersType << " n, const char* const* t) {\n"
        << "    " << T << "* s = (" << T << "*)self;\n"
        << "    " << (info.hasDefaults ? "*s = " + T + "__defaults;" : "*s = (" + T + "){ 0 };") << "\n"
        << "    mp__fill_" << T << "(s, n, t);\n}\n";
    if (!ps1) {
        out << "static void mp__apply_" << T << "(void* self, const double* n, const char* const* t) {\n"
            << "    mp__fill_" << T << "((" << T << "*)self, n, t);\n}\n";
        out << "static void mp__read_" << T << "(const void* self, double* n) {\n"
            << "    const " << T << "* s = (const " << T << "*)self;\n    (void)s; (void)n;\n";
        for (const CScriptField& field : info.fields) {
            const int i = field.moduleField;
            const std::string member = "s->" + field.name;
            if (field.kind == "float" || field.kind == "int") out << "    n[" << i << "] = (double)" << member << ";\n";
            else if (field.kind == "bool") out << "    n[" << i << "] = " << member << " ? 1.0 : 0.0;\n";
            else if (field.kind == "vec3")
                out << "    n[" << i << "] = " << member << ".x; n[" << i + 1 << "] = " << member
                    << ".y; n[" << i + 2 << "] = " << member << ".z;\n";
            else if (field.kind == "entity") out << "    n[" << i << "] = (double)" << member << ".handle;\n";
        }
        out << "}\n";
    }

    // Events.
    for (size_t m = 0; m < info.methods.size(); ++m) {
        const CScriptMethod& method = info.methods[m];
        const bool timed = method.name == "Update" || method.name == "LateUpdate";
        out << "static void mp__m" << m << "_" << T << "(void* self, const MpCallArgs* a) {\n    (void)a;\n    "
            << method.cName << "((" << T << "*)self";
        if (method.parameterCount == 2) out << (timed ? ", a->dt" : ", a->other");
        out << ");\n}\n";
    }
    out << "static const MpGlueMethod mp__methods_" << T << "[] = {\n";
    for (size_t m = 0; m < info.methods.size(); ++m)
        out << "    { " << CString(info.methods[m].name) << ", mp__m" << m << "_" << T << " },\n";
    if (info.methods.empty()) out << "    { 0, 0 },\n";
    out << "};\n";

    if (ps1) {
        out << "static " << T << " mp__pool_" << T << "[" << std::max<size_t>(1, ps1PoolCapacity) << "];\n"
            << "static uint16_t mp__used_" << T << ";\n"
            << "const MpPs1Module mp__ps1_module_" << T << " = { sizeof(" << T << "), "
            << std::max<size_t>(1, ps1PoolCapacity) << ", mp__pool_" << T << ", &mp__used_" << T
            << ", mp__init_" << T << ", " << info.methods.size() << ", mp__methods_" << T << " };\n";
    } else {
        out << "const MpGlueModule mp__module_" << T << " = {\n    " << CString(T) << ", sizeof(" << T
            << "), _Alignof(" << T << "), " << CString(info.layout) << ",\n    mp__init_" << T
            << ", mp__apply_" << T << ", mp__read_" << T << ", " << info.methods.size()
            << ", mp__methods_" << T << "\n};\n";
    }
    return out.str();
}

// ── The desktop script library ─────────────────────────────────────────────


static bool IsLibPath(const fs::path& relative) {
    for (const auto& part : relative) if (part == "lib") return true;
    return false;
}


static long long FileTime(const fs::path& path) {
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    return ec ? 0 : static_cast<long long>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count());
}

LibraryInputs ScanLibraryInputs(const fs::path& projectRoot) {
    LibraryInputs inputs;
    std::ostringstream fingerprint;
    fingerprint << MIPSYNC_GLUE_VERSION << '|';
    const fs::path assets = projectRoot / "assets";
    std::error_code ec;
    std::vector<fs::path> files;
    if (fs::is_directory(assets, ec))
        for (auto it = fs::recursive_directory_iterator(assets, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".c" || ext == ".h") files.push_back(it->path());
        }
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        const long long time = FileTime(file);
        fingerprint << PathUtf8::ToString(file) << ':' << fs::file_size(file, ec) << ':' << time << '|';
        if (file.extension() != ".c") continue;
        (IsLibPath(file.lexically_relative(assets)) ? inputs.libs : inputs.scripts).push_back(file);
    }
    const Toolchain& tc = FindToolchain();
    for (const char* header : { "mipsync.h", "mipsync_glue.h", "mipsync_host_ids.h" })
        fingerprint << header << ':' << FileTime(tc.includeDir / header) << '|';
    inputs.hash = std::to_string(std::hash<std::string>{}(fingerprint.str()));
    return inputs;
}

std::vector<std::string> LibraryCompileArguments(const fs::path& projectRoot) {
    const Toolchain& tc = FindToolchain();
    return { "-std=gnu11", "-g", "-O1", "-fno-sanitize=all", "-fvisibility=hidden",
             "-Wall", "-Wno-unused-function", "-Wno-unused-parameter",
             "-I" + PathUtf8::ToString(tc.includeDir),
             "-I" + PathUtf8::ToString(projectRoot / "assets" / "scripts" / "lib") };
}

#ifdef _WIN32
static constexpr const char* kLibraryExtension = ".dll";
#elif defined(__APPLE__)
static constexpr const char* kLibraryExtension = ".dylib";
#else
static constexpr const char* kLibraryExtension = ".so";
#endif

bool CompileDesktopLibrary(const fs::path& projectRoot, const LibraryInputs& inputs, const fs::path& library,
                    std::vector<std::string>& errors) {
    const Toolchain& tc = FindToolchain();
    if (!tc.Valid()) {
        errors.push_back("The C compiler (Zig) bundled with Mipsync was not found; reinstall the editor.");
        return false;
    }
    const fs::path dir = DesktopBuildDirectory(projectRoot);
    std::error_code ec;
    fs::remove_all(dir / "glue", ec);
    fs::create_directories(dir / "glue", ec);

    std::vector<std::string> sources;
    std::ostringstream registry;
    registry << "/* Generated by Mipsync. Do not edit. */\n#include <mipsync_glue.h>\n"
                "const MpHostApi* mp__api;\n";
    std::vector<std::string> names;
    for (const fs::path& script : inputs.scripts) {
        std::vector<std::string> found;
        auto module = Reflect(script, found);
        errors.insert(errors.end(), found.begin(), found.end());
        if (!module) continue;
        if (std::find(names.begin(), names.end(), module->className) != names.end()) {
            errors.push_back(PathUtf8::ToString(script) + ":1:1: error: another script is also named " +
                             module->className);
            continue;
        }
        names.push_back(module->className);
        const fs::path glue = dir / "glue" / (module->className + ".c");
        std::ofstream(glue, std::ios::binary) << GenerateGlue(*module, GlueTarget::Desktop);
        sources.push_back(PathUtf8::ToString(glue));
        registry << "extern const MpGlueModule mp__module_" << module->className << ";\n";
    }
    if (!errors.empty()) return false;
    registry << "static const MpGlueModule* const mp__modules[] = {\n";
    for (const std::string& name : names) registry << "    &mp__module_" << name << ",\n";
    if (names.empty()) registry << "    0,\n";
    registry << "};\n"
#ifdef _WIN32
                "__declspec(dllexport)\n"
#else
                "__attribute__((visibility(\"default\")))\n"
#endif
                "const MpGlueModule* const* " MIPSYNC_GLUE_REGISTER "(const MpHostApi* api, uint32_t* count, uint32_t* version) {\n"
                "    mp__api = api;\n    *count = " << names.size() << ";\n    *version = MIPSYNC_GLUE_VERSION;\n"
                "    return mp__modules;\n}\n";
    std::ofstream(dir / "glue" / "registry.c", std::ios::binary) << registry.str();
    sources.push_back(PathUtf8::ToString(dir / "glue" / "registry.c"));
    for (const fs::path& lib : inputs.libs) sources.push_back(PathUtf8::ToString(lib));

    std::vector<std::string> argv = { PathUtf8::ToString(tc.zig), "cc", "-shared" };
    for (const std::string& arg : LibraryCompileArguments(projectRoot)) argv.push_back(arg);
    argv.push_back("-o");
    argv.push_back(PathUtf8::ToString(library));
    argv.insert(argv.end(), sources.begin(), sources.end());
    const ProcessResult run = RunProcess(argv, projectRoot);
    for (const std::string& line : CleanDiagnostics(run.output, false))
        if (line.find("error:") == std::string::npos) std::fprintf(stderr, "%s\n", line.c_str());
    if (run.exitCode != 0) {
        auto found = CleanDiagnostics(run.output, true);
        if (found.empty()) found.push_back("C scripts failed to compile:\n" + run.output);
        errors.insert(errors.end(), found.begin(), found.end());
        return false;
    }
    return true;
}

const char* DesktopLibraryExtension() { return kLibraryExtension; }

fs::path DesktopBuildDirectory(const fs::path& projectRoot) {
    return projectRoot / ".nostalty" / "scripts" / "desktop";
}

void WriteEditorSupport(const fs::path& projectRoot) {
    const LibraryInputs inputs = ScanLibraryInputs(projectRoot);
    const Toolchain& tc = FindToolchain();
    nlohmann::json commands = nlohmann::json::array();
    auto add = [&](const fs::path& file) {
        nlohmann::json args = nlohmann::json::array({ "clang", "-xc" });
        for (const std::string& arg : LibraryCompileArguments(projectRoot)) args.push_back(arg);
        args.push_back("-c");
        args.push_back(PathUtf8::ToString(file));
        commands.push_back({ { "directory", PathUtf8::ToString(projectRoot) },
                             { "file", PathUtf8::ToString(file) }, { "arguments", args } });
    };
    for (const fs::path& file : inputs.scripts) add(file);
    for (const fs::path& file : inputs.libs) add(file);
    std::error_code ec;
    const fs::path dir = DesktopBuildDirectory(projectRoot);
    fs::create_directories(dir, ec);
    const std::string text = commands.dump(2);
    std::ifstream current(dir / "compile_commands.json", std::ios::binary);
    std::ostringstream existing;
    existing << current.rdbuf();
    if (existing.str() != text) std::ofstream(dir / "compile_commands.json", std::ios::binary) << text;
    // clangd (VS Code, CLion, Neovim, ...) finds the database through .clangd.
    const fs::path clangd = projectRoot / ".clangd";
    if (!fs::exists(clangd, ec))
        std::ofstream(clangd, std::ios::binary)
            << "# Written by Mipsync so C scripts get completion and errors in any clangd editor.\n"
               "CompileFlags:\n  CompilationDatabase: .nostalty/scripts/desktop\n";
    (void)tc;
}

std::string PlayerLibraryName() { return std::string("scripts") + kLibraryExtension; }

bool BuildPlayerLibrary(const fs::path& projectRoot, const fs::path& output, std::vector<std::string>& errors) {
    const LibraryInputs inputs = ScanLibraryInputs(projectRoot);
    if (inputs.scripts.empty()) return true;
    return CompileDesktopLibrary(projectRoot, inputs, output, errors);
}

} // namespace MipsyncEngine::CScript
