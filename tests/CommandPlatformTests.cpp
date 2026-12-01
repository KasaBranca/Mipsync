#include "command/CommandExecutor.h"
#include "command/CommandLine.h"
#include "command/CoreCommands.h"
#include "command/IpcTransport.h"
#include "command/SymbolRegistry.h"
#include "command/ResultRenderer.h"
#include "EngineVersion.h"
#include "mips/Compiler.h"
#include "mips/Lexer.h"
#include "mips/Parser.h"
#include "mips/MipsScriptLoader.h"
#include "bootstrap/AgentIntegration.h"
#include "core/RuntimePaths.h"
#include "project/Project.h"

#include <iostream>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <chrono>

using namespace MipsyncEngine::Command;

namespace {

bool Check(bool condition, const char* message) {
    if (!condition) std::cerr << "FAILED: " << message << '\n';
    return condition;
}

} // namespace

int main() {
    CommandRegistry commands;
    SymbolRegistry symbols;
    RegisterCoreCommands(commands, symbols);
    CommandContext context;
    context.engineVersion = MIPSYNC_ENGINE_VERSION;
    context.commands = &commands;
    context.symbols = &symbols;
    CommandExecutor executor(commands);
    {
        const auto root=std::filesystem::temp_directory_path()/("mipsync-cli-report-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root);
        auto run=[&](std::string command,Json arguments=Json::object()){CommandRequest request;request.command=std::move(command);request.arguments=std::move(arguments);return executor.Execute(request,context);};
        auto compile=[&](const char* name,const std::string& source){auto path=root/(std::string(name)+".mips");std::ofstream(path)<<source;return run("language.compile",{{"file",path.string()}});};
        auto large=compile("Large","class Large : MipsBehaviour { public int[] board; void Start() { board = new int[200]; } }");
        const auto literalSource=std::string("class Literal : MipsBehaviour { public int[] cells; void Start() { cells = [")+[] {std::string values;for(int i=0;i<112;++i){if(i)values+=",";values+=std::to_string(i%28);}return values;}()+"]; } }";
        const auto literal=compile("Literal",literalSource);
        const auto limits=run("language.limits");
        if(!large.success||large.value["ps1Compatible"]!=false||large.value["modules"][0]["ps1Diagnostics"].empty()||
            !literal.success||literal.value["ps1Compatible"]!=false||limits.value["arrayElements"]!=32||!limits.value["methodBytecodeBytes"].is_null()||limits.value["backend"]!="native-mips-aot")return 1;
        std::string big="class Big : MipsBehaviour { public int score; void Update() {";for(int i=0;i<900;++i)big+="score = score + 1;";big+="} }";
        const auto bytes=compile("Big",big);if(!bytes.success||bytes.value["ps1Compatible"]!=true)return 1;
        std::string constants="class Constants : MipsBehaviour { public int score; void Update() {";for(int i=0;i<140;++i)constants+="score = "+std::to_string(i)+";";constants+="} }";
        const auto pool=compile("Constants",constants);if(!pool.success||pool.value["ps1Compatible"]!=true)return 1;
        Json files=Json::array();for(int i=0;i<5;++i){auto name="Module"+std::to_string(i);compile(name.c_str(),"class "+name+" : MipsBehaviour { void Update() {} }");files.push_back((root/(name+".mips")).string());}
        const auto aggregate=run("language.validate",{{"files",files},{"bindings",33}});if(aggregate.value["ps1Compatible"]!=false)return 1;
        const auto nativeAggregate=run("language.validate",{{"files",files},{"bindings",5}});if(nativeAggregate.value["ps1Compatible"]!=true)return 1;
        const auto inlined=compile("Inlined","class Inlined : MipsBehaviour {\n float Helper(float v) { return v + 1.0; }\n void Start() { float v = Helper(2.0); }\n }");
        if(!inlined.success||inlined.value["ps1Compatible"]!=true)return 1;
        const auto located=compile("Unsupported","class Unsupported : MipsBehaviour {\n void Helper() {}\n void Start() { Missing(); }\n }");
        if(located.success||located.diagnostics.empty()||located.diagnostics.front().location.value("line",0)!=3)return 1;
        const auto properties=run("describe",{{"symbol","Transform"}});if(properties.value["properties"].size()<3)return 1;
        const auto catalog=run("component.list");if(catalog.value["components"].size()!=20)return 1;
        const auto target=run("language.compile",{{"file",(root/"Large.mips").string()},{"target","ps1"}});if(target.success)return 1;
        const auto ui=compile("Score","class Score : MipsBehaviour { void Update() { UI.SetTextNumber(12, 100); UI.SetText(12, \"READY\"); UI.SetColor(12, 1, 0, 0, 1); } }");
        if(!ui.success||ui.value["ps1Compatible"]!=true)return 1;
        const auto destroy=compile("DestroyTarget","class DestroyTarget : MipsBehaviour { void OnTriggerEnter() { Destroy(gameObject); Destroy(Physics.otherEntityId); } void OnTriggerExit() {} void OnDestroy() {} }");
        if(!destroy.success||destroy.value["ps1Compatible"]!=true)return 1;
        std::filesystem::remove_all(root);
        std::cout<<"Report regression: array/literal/constant/code/module/instance limits, source diagnostics, discovery and common UI APIs passed\n";
    }

    bool ok = true;
    {
        const auto options=ParseCommandLine({"entity","list","--with-transform","--with-bounds","--fields","entities.id,entities.bounds","--max-depth","3","--output-format","compact","--out","report.json","--quiet"},commands);
        ok &= Check(options.valid&&options.json&&options.compact&&options.quiet&&options.maxDepth==3&&options.request.arguments.value("with-bounds",false),"workflow flags parse without consuming adjacent options");
        ok &= Check(!ParseCommandLine({"scene","capture","--position","nan,0,0","--width","bad"},commands).valid,"capture rejects malformed dimensions");
        const Json input={{"entities",Json::array({{{"id",1},{"name","A"},{"bounds",{{"min",{0,0,0}}}}},{{"id",2},{"name","B"},{"bounds",nullptr}}})},{"large","omitted"}};
        const auto selected=ProjectOutput(input,"entities.id,entities.bounds");
        ok &= Check(selected["entities"].size()==2&&selected["entities"][0]["id"]==1&&selected["entities"][1]["id"]==2&&!selected.contains("large")&&!selected["entities"][0].contains("name"),"field projection merges columns in arrays without changing rows");
        ok &= Check(ProjectOutput(input,"",0).value("omitted",false),"depth limit marks omitted structures");
        for(const char* id:{"scene.capture","scene.summary","entity.frame","entity.bounds","entity.overlap","scene.raycast","material.list","material.inspect","asset.list","promodeler.create","promodeler.set","promodeler.describe","commands"})
            ok &= Check(commands.Find(id)!=nullptr,"workflow commands are discoverable");
        CommandRequest help;help.command="help";help.arguments={{"path","promodeler"}};
        const auto listed=executor.Execute(help,context);
        ok &= Check(listed.success&&listed.value["commands"].size()==3,"help filters workflow namespace");
    }
    for(const char* id:{"model.inspect","animation.list","model.extract","animator.set","skinned-mesh.set","component.set",
        "animator.controller.inspect","animator.controller.validate","animator.controller.schema",
        "animator.controller.set","animator.controller.state.set","animator.controller.parameter.set","animator.controller.transition.set","runtime.animator"})
        ok &= Check(commands.Find(id)!=nullptr,"animation authoring command is discoverable");
    {
        CommandRequest schema;schema.command="animator.controller.schema";
        const auto result=executor.Execute(schema,context);
        ok &= Check(result.success&&result.value["properties"]["states"]["items"]["properties"].contains("stack"),"public controller schema includes clip stack references");
        CommandRequest query;query.command="search";query.arguments={{"query","animation bones layers mask punch"},{"kind","command"},{"namespace","model"}};
        const auto found=executor.Execute(query,context);
        ok &= Check(found.success&&found.value["matches"].size()>=2,"filtered multiword search discovers model metadata and region extraction");
        CommandRequest catalog;catalog.command="component.list";
        const auto listed=executor.Execute(catalog,context);
        for(const auto& c:listed.value["components"])
            if(c["name"]=="Animator"||c["name"]=="SkinnedMeshRenderer")
                ok &= Check(!c["properties"].empty(),"animation component properties are discoverable");
    }
    ok &= Check(commands.Find("entity.inspect") != nullptr, "editor command is discoverable");
    ok &= Check(commands.Find("entity.create") != nullptr, "entity creation command is discoverable");
    ok &= Check(commands.Find("entity.select") != nullptr, "entity selection command is discoverable");
    ok &= Check(commands.Find("entity.transform") != nullptr, "entity transform command is discoverable");
    ok &= Check(commands.Find("entity.delete") != nullptr, "entity deletion command is discoverable");
    ok &= Check(commands.Find("entity.duplicate") != nullptr, "entity duplication command is discoverable");
    ok &= Check(commands.Find("component.add") != nullptr, "component authoring command is discoverable");
    ok &= Check(commands.Find("material.create") != nullptr, "material creation command is discoverable");
    ok &= Check(commands.Find("material.apply") != nullptr, "material assignment command is discoverable");
    ok &= Check(commands.Find("scene.get-json") != nullptr, "scene serialization command is discoverable");
    ok &= Check(commands.Find("scene.patch") != nullptr, "generic scene patch command is discoverable");
    ok &= Check(commands.Find("scene.open") != nullptr, "scene open command is discoverable");
    ok &= Check(commands.Find("editor.dialog.inspect") != nullptr && commands.Find("editor.dialog.respond") != nullptr,
                "pending dialog inspection and responses are discoverable");
    ok &= Check(commands.Find("build.cancel") != nullptr, "build cancellation is discoverable");
    const auto buildParsed = ParseCommandLine({"build", "start", "ps1", "--save-current", "true"}, commands);
    ok &= Check(buildParsed.valid && buildParsed.request.arguments.value("save-current", false),
                "build parses explicit save policy");
    const auto dialogParsed = ParseCommandLine({"editor", "dialog", "respond", "scene_save", "cancel"}, commands);
    ok &= Check(dialogParsed.valid && dialogParsed.request.arguments.value("dialog", "") == "scene_save" &&
                dialogParsed.request.arguments.value("action", "") == "cancel", "dialog response parses nested command and action");
    ok &= Check(commands.Find("ide.open") != nullptr, "IDE open command is discoverable");
    ok &= Check(symbols.Find("Transform.position") != nullptr, "Mips# symbol is discoverable");

    CommandRequest search;
    search.command = "search";
    search.requestId = "test-search";
    search.arguments = {{"query", "move every frame"}, {"limit", 10}};
    const auto searchResult = executor.Execute(search, context);
    ok &= Check(searchResult.success, "search executes");
    ok &= Check(searchResult.value["matches"].is_array(), "search returns typed matches");

    CommandRequest invalid;
    invalid.command = "entity.inspect";
    invalid.arguments = {{"entity", "Player"}};
    const auto invalidResult = executor.Execute(invalid, context);
    ok &= Check(!invalidResult.success, "editor-only command fails without editor");
    ok &= Check(!invalidResult.diagnostics.empty() &&
                invalidResult.diagnostics.front().code == "MIPSYNC_EDITOR_REQUIRED",
                "editor-only failure is structured");

    const auto parsed = ParseCommandLine({"entity", "inspect", "Player", "--json"}, commands);
    ok &= Check(parsed.valid && parsed.request.command == "entity.inspect", "hierarchical CLI command parses");
    ok &= Check(parsed.request.arguments.value("entity", "") == "Player", "positional argument maps from metadata");
    ok &= Check(parsed.json, "global JSON option parses");
    const auto openParsed = ParseCommandLine(
        {"scene", "open", "scenes/Title.nscene", "--save-current", "true", "--json"}, commands);
    ok &= Check(openParsed.valid && openParsed.request.command == "scene.open" &&
                openParsed.request.arguments.value("path", "") == "scenes/Title.nscene" &&
                openParsed.request.arguments.value("save-current", false),
                "scene open parses destination and save policy");

    const auto createParsed = ParseCommandLine(
        {"entity", "create", "CLI Cube", "--primitive", "cube", "--x", "2", "--y", "1.5"},
        commands);
    ok &= Check(createParsed.valid && createParsed.request.command == "entity.create",
                "entity create command parses from descriptor metadata");
    ok &= Check(createParsed.request.arguments.value("name", "") == "CLI Cube" &&
                createParsed.request.arguments.value("primitive", "") == "cube" &&
                createParsed.request.arguments.value("x", 0.0) == 2.0,
                "entity create typed arguments are populated");

    const auto selectParsed = ParseCommandLine({"entity", "select", "CLI Cube"}, commands);
    ok &= Check(selectParsed.valid && selectParsed.request.command == "entity.select" &&
                selectParsed.request.arguments.value("entity", "") == "CLI Cube",
                "entity select command parses from descriptor metadata");

    const auto materialParsed = ParseCommandLine(
        {"material", "create", "assets/materials/Brick.nmat", "0.7", "0.2", "0.1"}, commands);
    ok &= Check(materialParsed.valid && materialParsed.request.command == "material.create" &&
                materialParsed.request.arguments.value("r", 0.0) == 0.7 &&
                materialParsed.request.arguments.value("a", 0.0) == 1.0,
                "material create parses typed color channels and default alpha");

    const auto patchParsed = ParseCommandLine(
        {"scene", "patch", "[{\"op\":\"replace\",\"path\":\"/version\",\"value\":1}]", "--confirm", "true"}, commands);
    ok &= Check(patchParsed.valid && patchParsed.request.command == "scene.patch" &&
                patchParsed.request.arguments.at("patch").is_array() &&
                patchParsed.request.arguments.value("confirm", false),
                "scene patch parses structured JSON and confirmation");

    const auto deleteParsed = ParseCommandLine(
        {"entity", "delete", "CLI Cube", "--confirm", "true"}, commands);
    ok &= Check(deleteParsed.valid && deleteParsed.request.arguments.value("confirm", false),
                "dangerous deletion requires a typed confirmation argument");

    CommandRequest describe;
    describe.command = "describe";
    describe.arguments = {{"symbol", "Transform.position"}};
    const auto describeResult = executor.Execute(describe, context);
    ok &= Check(describeResult.success, "describe executes");
    ok &= Check(describeResult.value["descriptor"]["id"] == "Transform.position", "describe returns exact symbol");

    CommandRequest rootDescribe;
    rootDescribe.command = "describe";
    const auto rootDescribeResult = executor.Execute(rootDescribe, context);
    bool foundEntityNamespace = false;
    if (rootDescribeResult.success) {
        for (const auto& child : rootDescribeResult.value["children"])
            foundEntityNamespace |= child.value("id", "") == "entity" && child.value("kind", "") == "namespace";
    }
    ok &= Check(foundEntityNamespace, "root discovery collapses commands into namespaces");

    CommandRequest compile;
    compile.command = "language.compile";
    compile.arguments = {{"file", (std::filesystem::path(__FILE__).parent_path() /
                                    "mips" / "InvalidSyntax.mips").string()}};
    const auto compileResult = executor.Execute(compile, context);
    ok &= Check(!compileResult.success && !compileResult.diagnostics.empty(),
                "compiler errors are returned as structured diagnostics");
    ok &= Check(!compileResult.diagnostics.empty() &&
                compileResult.diagnostics.front().location.value("line", 0) > 0,
                "compiler diagnostic contains source location");

    {
        const std::string source =
            "class ButtonHandlers : MipsBehaviour { "
            "public AudioSource sound; "
            "public void HandleClick() { sound.Play(); var phase = Animator.GetNormalizedTime(\"Walk\"); } "
            "void HiddenHelper() {} "
            "public void WithArgument(float value) {} "
            "}";
        MipsyncEngine::Mips::Lexer lexer(source, "ButtonHandlers.mips");
        const auto tokens = lexer.Tokenize();
        MipsyncEngine::Mips::Parser parser(tokens, "ButtonHandlers.mips");
        auto program = parser.ParseProgram();
        std::vector<std::string> compilerErrors;
        auto module = program && !program->classes.empty()
            ? MipsyncEngine::Mips::CompileClass(*program->classes.front(), program.get(),
                                                "ButtonHandlers.mips", compilerErrors)
            : nullptr;
        const auto* click = module ? module->FindMethod("HandleClick") : nullptr;
        const auto* hidden = module ? module->FindMethod("HiddenHelper") : nullptr;
        const auto* withArgument = module ? module->FindMethod("WithArgument") : nullptr;
        ok &= Check(module && compilerErrors.empty(), "button handler fixture compiles");
        ok &= Check(module && module->fields.size() == 1 &&
                    module->fields[0].valueKind == MipsyncEngine::Mips::FieldValueKind::EntityReference,
                    "AudioSource inspector fields carry entity references rather than raw numeric fields");
        ok &= Check(click && click->isPublic && click->parameterCount == 0 &&
                    click->returnType == "void", "public no-argument button method metadata is preserved");
        ok &= Check(hidden && !hidden->isPublic, "non-public method metadata is preserved");
        ok &= Check(withArgument && withArgument->parameterCount == 1,
                    "button dropdown can reject methods with arguments");
    }

    {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() / "mipsync_script_resolver_test";
        const std::filesystem::path scripts = root / "assets" / "scripts";
        std::error_code ec;
        std::filesystem::create_directories(scripts, ec);
        {
            std::ofstream script(scripts / "Safe.mips");
            script << "class Safe : MipsBehaviour { void Start() {} }";
        }
        std::string resolveError;
        const auto legacyResolved = MipsyncEngine::Mips::MipsScriptLoader::ResolvePath(
            root, "Safe.mips", resolveError);
        ok &= Check(!legacyResolved.empty() && resolveError.empty(),
                    "legacy script filename resolves under project assets/scripts");
        const auto escaped = MipsyncEngine::Mips::MipsScriptLoader::ResolvePath(
            root, "../outside.mips", resolveError);
        ok &= Check(escaped.empty() && !resolveError.empty(),
                    "script resolver rejects project-root traversal");
        {
            std::ofstream script(scripts / "Broken.mips");
            script << "class Broken : MipsBehaviour { void Update() { UnsupportedCall(); } }";
        }
        std::vector<std::string> compileErrors;
        const auto brokenModule = MipsyncEngine::Mips::MipsScriptLoader::CompileFile(root, "Broken.mips", compileErrors);
        ok &= Check(!brokenModule && !compileErrors.empty(),
                    "script loader rejects partial bytecode after compiler errors");
        compileErrors.clear();
        const auto safeModule = MipsyncEngine::Mips::MipsScriptLoader::CompileFile(root, "Safe.mips", compileErrors);
        ok &= Check(safeModule && compileErrors.empty(), "script loader still accepts valid source");
        std::filesystem::remove_all(root, ec);
    }

    CommandRequest protocolRequest;
    protocolRequest.requestId = "round-trip";
    protocolRequest.command = "entity.inspect";
    protocolRequest.arguments = {{"entity", "Player"}};
    protocolRequest.projectPath = "project";
    const auto roundTrip = CommandRequest::FromJson(protocolRequest.ToJson());
    ok &= Check(roundTrip.requestId == protocolRequest.requestId &&
                roundTrip.command == protocolRequest.command &&
                roundTrip.arguments == protocolRequest.arguments,
                "versioned IPC request round-trips through JSON");

    EditorInstanceInfo instanceInfo;
    instanceInfo.instanceId = "123";
    instanceInfo.projectPath = "project";
    instanceInfo.executablePath = "C:/Mipsync/v1/MipsyncEngine.exe";
    const auto instanceRoundTrip = EditorInstanceInfo::FromJson(instanceInfo.ToJson());
    ok &= Check(instanceRoundTrip.executablePath == instanceInfo.executablePath,
                "Editor executable path round-trips for version-matched Skill setup");

    {
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "mipsync_agent_integration_test";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
        {
            std::ofstream project(root / MipsyncEngine::Project::kProjectFile);
            project << "{}";
        }
        {
            std::ofstream instructions(root / "AGENTS.md");
            instructions << "# User instructions\n\nKeep this text.\n";
        }

        const fs::path repositoryRoot = fs::path(__FILE__).parent_path().parent_path();
        const fs::path installRoot = root / "fake_editor_version";
        const std::string cliName = std::string("mipsync") + MipsyncEngine::kExecutableSuffix;
        fs::create_directories(installRoot / "skills", ec);
        fs::copy(repositoryRoot / "skills" / "mipsync-cli",
                 installRoot / "skills" / "mipsync-cli",
                 fs::copy_options::recursive, ec);
        {
            std::ofstream cli(installRoot / cliName);
            cli << "test";
        }

        const auto first = MipsyncEngine::EnsureAgentIntegration(root, installRoot);
        ok &= Check(first.success, "project Agent Skill setup succeeds");
        ok &= Check(fs::is_regular_file(root / ".agents" / "skills" /
                                        "mipsync-cli" / "SKILL.md"),
                    "project Agent Skill is installed in the discovery directory");

        std::ifstream instructions(root / "AGENTS.md");
        const std::string contents((std::istreambuf_iterator<char>(instructions)),
                                   std::istreambuf_iterator<char>());
        ok &= Check(contents.find("Keep this text.") != std::string::npos,
                    "existing AGENTS.md instructions are preserved");
        ok &= Check(contents.find("MUST invoke `$mipsync-cli`") != std::string::npos,
                    "AGENTS.md requires the Mipsync Skill");

        std::ifstream runtimeBinding(root / ".agents" / "skills" / "mipsync-cli" /
                                     "references" / "runtime.md");
        const std::string runtimeContents((std::istreambuf_iterator<char>(runtimeBinding)),
                                          std::istreambuf_iterator<char>());
        ok &= Check(runtimeContents.find((installRoot / cliName).string()) !=
                        std::string::npos,
                    "Agent Skill records the matching Editor version CLI path");

        const auto second = MipsyncEngine::EnsureAgentIntegration(root, installRoot);
        ok &= Check(second.success && !second.skillUpdated && !second.instructionsUpdated,
                    "project Agent Skill setup is idempotent");
        runtimeBinding.close();
        instructions.close();
        const auto skill = root / ".agents/skills/mipsync-cli";
        // Simulate switching an existing project to another Editor version,
        // including same-size changed documentation and a retired reference.
        {
            std::ofstream(installRoot / "skills/mipsync-cli/SKILL.md", std::ios::binary) << "new bundled skill";
            std::ofstream(skill / "SKILL.md", std::ios::binary) << "old bundled skill";
            std::ofstream(skill / "references/retired.md") << "old command API";
        }
        const auto newInstall = root / "next_editor_version";
        fs::copy(installRoot, newInstall, fs::copy_options::recursive, ec);
        const auto upgraded = MipsyncEngine::EnsureAgentIntegration(root, newInstall);
        ok &= Check(upgraded.success && upgraded.skillUpdated, ("existing project Skill upgrades with Editor version: " + upgraded.error).c_str());
        std::ifstream upgradedFile(skill / "SKILL.md", std::ios::binary);
        const std::string upgradedText((std::istreambuf_iterator<char>(upgradedFile)), {});
        ok &= Check(upgradedText == "new bundled skill", "Skill replaces even same-size old content");
        ok &= Check(!fs::exists(skill / "references/retired.md"), "retired Skill references are removed");
        std::ifstream newBinding(skill / "references/runtime.md");
        const std::string bindingText((std::istreambuf_iterator<char>(newBinding)), {});
        ok &= Check(bindingText.find((newInstall / cliName).string()) != std::string::npos,
                    "upgraded Skill binds to new Editor CLI");
        const auto reopened = MipsyncEngine::EnsureAgentIntegration(root, newInstall);
        ok &= Check(reopened.success && !reopened.skillUpdated && !reopened.instructionsUpdated,
                    "reopening upgraded project is idempotent");
        fs::remove_all(root, ec);
    }

    if (ok) std::cout << "Command Platform tests passed\n";
    return ok ? 0 : 1;
}
