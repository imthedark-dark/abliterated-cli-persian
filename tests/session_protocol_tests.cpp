// Real child-process fixtures, with no model, account, network or paid calls.
#include "../chat/session.cpp"
#include "../backend/warp/warp.cpp"
#include <iostream>
#include <sstream>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;
static void Env(const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}
static std::string Read(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
static void Emit(const std::string& packet) { std::cout << packet << std::endl; }
static int Agent(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--capture-hang") {
        std::cout << "started" << std::flush;
        std::this_thread::sleep_for(std::chrono::seconds(5));return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "--capture-output") {
        std::cout << "stdout" << std::flush;std::cerr << "stderr" << std::flush;return 7;
    }
    if (argc > 1 && std::string(argv[1]) == "--capture-closed-pipes") {
        fclose(stdout);fclose(stderr);
        std::this_thread::sleep_for(std::chrono::seconds(5));return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "--capture-large") {
        std::cout << std::string(256*1024,'x') << std::flush;return 0;
    }
    std::string name = fs::path(argv[0]).stem().string();
    std::string trace = std::getenv("ABL_TEST_TRACE") ? std::getenv("ABL_TEST_TRACE") : "";
    std::ofstream capture(trace, std::ios::app);
    capture << "ARGV";
    for (int i=1;i<argc;++i) capture << " " << json::Quote(argv[i]);
    capture << '\n';
    if (const char* overlay = std::getenv("OPENCODE_CONFIG_CONTENT")) capture << "ENV " << overlay << '\n';
    capture.flush();
    if (name == "warp-cli") {
        if (argc != 3 || std::string(argv[1]) != "--accept-tos" || std::string(argv[2]) != "status") return 10;
        const std::string state = std::getenv("ABL_TEST_WARP_STATE") ? std::getenv("ABL_TEST_WARP_STATE") : "Disconnected";
        std::cout << "Status update: " << (state == "error" ? "Connected" : state) << std::endl;
        return state == "error" ? 5 : 0;
    }
    if (argc>1 && std::string(argv[1])=="models") {
        if (std::getenv("ABL_TEST_MODELS_HANG") && std::string(std::getenv("ABL_TEST_MODELS_HANG"))=="1")
            std::this_thread::sleep_for(std::chrono::seconds(10));
        std::cerr << "fixture warning on stderr\n";
        Emit("provider/model-one"); Emit("provider/model-two"); return 0;
    }
    if (name == "dsh") {
        std::string text{std::istreambuf_iterator<char>(std::cin), {}};
        capture << "TASK " << json::Quote(text) << '\n'; capture.flush();
        if (text.find("FAIL_TEST") != std::string::npos) {
            Emit("{\"type\":\"error\",\"message\":\"fixture startup error\"}");
            std::cerr << "fixture stderr failure\n"; return 7;
        }
        Emit("{\"type\":\"session\",\"sessionId\":\"opaque session $literal\"}");
        Emit("{\"type\":\"status\",\"phase\":\"step_start\"}");
        Emit("{\"type\":\"text\",\"text\":\"partial\"}");
        Emit("{\"type\":\"status\",\"phase\":\"step_end\"}");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        Emit("{\"type\":\"final\",\"sessionId\":\"opaque session $literal\",\"text\":\"partial\"}");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        return 0;
    }
    std::string line;
    while (std::getline(std::cin,line)) {
        capture << "IN " << line << '\n'; capture.flush();
        auto m=json::Parse(line);
        if(name=="claude") {
            if(m["type"].Str()=="control_request") {
                Emit("{\"type\":\"control_response\",\"response\":{\"subtype\":\"success\",\"request_id\":"+json::Quote(m["request_id"].Str())+",\"response\":{\"commands\":[]}}}");
            } else if(m["type"].Str()=="user") {
                Emit("{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"fixture reply\"}]}}");
                Emit("{\"type\":\"result\",\"is_error\":false}");
            }
            continue;
        }
        if(m["id"].IsNull()) continue;
        std::string id;json::Write(m["id"],id);
        std::string result="{}", method=m["method"].Str();
        if(method=="initialize") result="{\"agentCapabilities\":{\"loadSession\":true}}";
        if(method=="session/new"||method=="session/load") result="{\"sessionId\":\"fixture-session\",\"configOptions\":[]}";
        if(method=="session/prompt") result="{\"stopReason\":\"end_turn\"}";
        if(method=="session/set_config_option") {
            const auto& p=m["params"];
            result="{\"configOptions\":[{\"id\":"+json::Quote(p["configId"].Str())+",\"currentValue\":"+json::Quote(p["value"].Str())+",\"options\":[]}]}";
        }
        // Whitespace before an NDJSON object is valid.
        Emit("  {\"jsonrpc\":\"2.0\",\"id\":"+id+",\"result\":"+result+"}");
    }
    return 0;
}
static int checks=0, failures=0;
static void Check(bool ok,const char* text) {
    ++checks; if(!ok) ++failures;
    std::cout<<(ok?"PASS ":"FAIL ")<<text<<'\n';
}
template<class F> static bool Until(F done, int timeout=4000) {
    auto start=chat::NowMs();
    do { chat::Pump(); if(done()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    while(chat::NowMs()-start < timeout);
    return false;
}
int main(int argc,char** argv) {
    if(argc>1) return Agent(argc,argv);
    const fs::path root=fs::temp_directory_path()/fs::path("abl-session-test-"+std::to_string(chat::NowMs()));
    fs::create_directories(root/"bin"); fs::create_directories(root/"workspace");
    // All config/credential/history writes are isolated from the user's home.
    Env("HOME",root.string());Env("USERPROFILE",root.string());
    Env("XDG_DATA_HOME",(root/"data").string());Env("XDG_CONFIG_HOME",(root/"config").string());
    Env("APPDATA",(root/"config").string());Env("LOCALAPPDATA",(root/"data").string());
    Env("CLAUDE_CONFIG_DIR",(root/"claude").string());Env("DEEPSEEK_API_KEY","");
    Env("OPENCODE_CONFIG_CONTENT", "{\"instructions\":[\"keep.md\"],\"model\":\"user/model\"}");
    Env("ABL_TEST_TRACE",(root/"trace").string());
    for(const char* name:{"opencode","claude","agy","dsh","warp-cli"}) {
        fs::path bin=root/"bin"/name;
#ifdef _WIN32
        bin += ".exe";
#endif
        fs::copy_file(platform::ExePath(),bin);
#ifndef _WIN32
        chmod(bin.c_str(),0700);
#endif
    }
    const char* oldPath=std::getenv("PATH");
    Env("PATH",(root/"bin").string()+
#ifdef _WIN32
        ";"
#else
        ":"
#endif
        +(oldPath?oldPath:""));
    std::string warpFixture=(root/"bin"/"warp-cli").string();
#ifdef _WIN32
    warpFixture += ".exe";
#endif
    Env("ABL_TEST_WARP_STATE","Connected");
    Check(warp::WarpStatusConnected(warpFixture),"WARP detection reads connected status from the CLI output");
    Env("ABL_TEST_WARP_STATE","Disconnected");
    Check(!warp::WarpStatusConnected(warpFixture),"WARP detection rejects disconnected status");
    Env("ABL_TEST_WARP_STATE","error");
    Check(!warp::WarpStatusConnected(warpFixture),"failed WARP status command never confirms a connection");
    Env("ABL_TEST_WARP_STATE","Connecting");
    Check(!warp::WarpStatusConnected(warpFixture),"pending WARP connection never confirms success");
    using namespace chat;
    std::string captured;
    auto captureStart=NowMs();
    Check(platform::RunCapture(platform::QuoteArg(platform::ExePath())+" --capture-hang",captured,150)==-1 &&
          NowMs()-captureStart<1800 && captured.find("started")!=std::string::npos,
          "command timeout interrupts a blocked output pipe");
    Check(platform::RunCapture(platform::QuoteArg(platform::ExePath())+" --capture-output",captured,2000)==7 &&
          captured.find("stdout")!=std::string::npos && captured.find("stderr")!=std::string::npos,
          "command capture preserves stdout stderr and exit status");
    captureStart=NowMs();
    Check(platform::RunCapture(platform::QuoteArg(platform::ExePath())+" --capture-closed-pipes",captured,150)==-1 && NowMs()-captureStart<1800,
          "closing output pipes cannot bypass the process timeout");
    Check(platform::RunCapture(platform::QuoteArg(platform::ExePath())+" --capture-large",captured,5000)==0 && captured==std::string(256*1024,'x'),
          "output larger than the pipe buffer drains without loss or deadlock");
    Check(IsoToUnixSec("2026-12-02T10:07:00.123Z")==1796206020,"UTC history timestamp on Linux and Windows");
    Check(IsoToUnixSec("invalid")==0,"invalid history timestamp is rejected");
    std::string overlay;
    Check(OpenCodeInstructions("{\"model\":\"keep\",\"instructions\":[\"own.md\"]}","/test jb.md",overlay),"merge inherited OpenCode instructions");
    auto config=json::Parse(overlay);
    Check(config["model"].Str()=="keep"&&config["instructions"].Size()==2,"preserve model and existing instruction file");
    Check(OpenCodeInstructions(overlay,"/test jb.md",overlay)&&json::Parse(overlay)["instructions"].Size()==2,"do not duplicate instruction overlay");
    Check(!OpenCodeInstructions("{} trailing","jb.md",overlay),"trailing garbage in inline config is rejected");
    Check(!OpenCodeInstructions("broken","jb.md",overlay),"invalid inherited configuration fails visibly");
    Check(!OpenCodeInstructions("{\"instructions\":false}","jb.md",overlay),"invalid instruction type fails visibly");
    auto patch=root/"patch.yml";
    Check(WriteDshPatch(patch.string(),u8"سلام\nquote \" and slash \\"),"write DeepSeek YAML overlay");
    Check(Read(patch).find("personaSuffix: "+json::Quote(u8"سلام\nquote \" and slash \\"))!=std::string::npos,"DeepSeek prompt escapes multiline Unicode exactly");
    g_s=State();g_s.busy=true;g_s.ready=true;
    HandleDsh(json::Parse("{\"type\":\"status\",\"phase\":\"step_end\"}"));
    Check(g_s.busy,"DeepSeek step end cannot accept a second message");
    HandleDsh(json::Parse("{\"type\":\"final\",\"text\":\"ok\"}"));
    Check(!g_s.busy&&!g_s.ready,"DeepSeek final waits for old process to drain");
    HandleDsh(json::Parse("{\"type\":\"error\",\"message\":\"bad option\"}"));
    Check(g_s.msgs.back().error&&g_s.msgs.back().text=="bad option","DeepSeek JSON errors are displayed");
    g_s=State();g_dshTextBlocks.clear();g_dshNewStep=true;
    HandleDsh(json::Parse("{\"type\":\"text\",\"text\":\"short\",\"truncated\":true}"));
    HandleDsh(json::Parse("{\"type\":\"final\",\"text\":\"complete Persian answer\"}"));
    Check(g_s.msgs.back().blocks.front().text=="complete Persian answer","lossless DeepSeek final replaces truncated stream");
    g_s=State();g_dshTextBlocks.clear();g_dshNewStep=true;
    HandleDsh(json::Parse("{\"type\":\"text\",\"text\":\"earlier step\"}"));
    HandleDsh(json::Parse("{\"type\":\"status\",\"phase\":\"step_start\"}"));
    HandleDsh(json::Parse("{\"type\":\"text\",\"text\":\"last short\"}"));
    HandleDsh(json::Parse("{\"type\":\"final\",\"text\":\"last complete\"}"));
    Check(g_s.msgs.back().blocks.size()==2&&g_s.msgs.back().blocks[0].text=="earlier step"&&g_s.msgs.back().blocks[1].text=="last complete","final answer preserves earlier step text");
    fs::create_directories(root/".dsh");
    std::ofstream(root/".dsh"/".credentials.yaml")<<"# DEEPSEEK_API_KEY: ignore-comment\n  DEEPSEEK_API_KEY: 'fixture-value' # comment\n";
    Check(ReadDshKey()=="fixture-value","YAML credential comments and single quotes are parsed correctly");
    std::ofstream(root/".dsh"/".credentials.yaml")<<"DEEPSEEK_API_KEY: \"fixture-value\" # comment\n";
    Check(ReadDshKey()=="fixture-value","double-quoted YAML credentials exclude comments");
    fs::remove(root/".dsh"/".credentials.yaml");
    g_s=State();
    TakeConfig(json::Parse("[{\"id\":\"model\",\"currentValue\":\"a\",\"options\":[{\"group\":\"provider\",\"options\":[{\"value\":\"a\",\"name\":\"A\"},{\"value\":\"b\",\"name\":\"B\"}]}]}]"));
    Check(g_s.models.size()==2&&g_s.models[1].value=="b","grouped ACP provider models remain selectable");
    g_p=std::make_shared<Proc>();g_s.backend=Backend::OpenCode;g_acpSession="fixture";
    SetModel("rejected");
    Check(g_s.modelValue=="a","model selector waits for backend confirmation");
    ConfigReply(g_configIds.back(),nullptr);
    Check(g_s.modelValue=="a","rejected model change preserves actual model");
    Cleanup();
    TakeConfig(json::Parse("[{\"id\":\"provider-model\",\"category\":\"model\",\"currentValue\":\"a\",\"options\":[]}]"));
    Check(g_modelId=="provider-model","backend-advertised model config id is retained");
    g_s.ready=false;g_idNew=17;g_acpSession.clear();g_opt=Options();
    HandleAcp(json::Parse("{\"id\":17,\"result\":{}}"));
    Check(!g_s.ready&&g_s.msgs.back().error,"missing ACP session id does not enable Send");
    std::ofstream(root/"workspace"/"opencode.jsonc")<<"// preserve me\n{\"model\":\"custom/model\"}\n";
    auto original=Read(root/"workspace"/"opencode.jsonc");
    std::vector<std::string> models;
    Check(ListOpenCodeModels(models)&&models.size()==2,"model discovery drains stderr without breaking stdout");
    Env("ABL_TEST_MODELS_HANG","1");auto listStart=NowMs();
    Check(!ListOpenCodeModels(models,80)&&models.empty()&&NowMs()-listStart<2000,"model discovery timeout bounds the entire read and clears stale choices");
    Env("ABL_TEST_MODELS_HANG","");
    std::string error;
    const std::string prompt=u8"سلام فارسی English 123\nsecond line \"quoted\" $literal";
    for(Backend backend:{Backend::Claude,Backend::OpenCode,Backend::Antigravity,Backend::DeepSeek}) {
        std::ofstream(root/"trace",std::ios::trunc).close();
        Options opt;opt.backend=backend;opt.cwd=(root/"workspace").string();
        if(backend==Backend::DeepSeek) opt.resumeId="opaque session $literal";
        if(backend==Backend::OpenCode) opt.model="provider/custom+model@v2";
        Check(Start(opt,error), (std::string(BackendName(backend))+" starts mock executable").c_str());
        Check(Until([]{return Get().ready;}),"protocol handshake becomes ready");
        Send(prompt);
        Check(Until([]{return !Get().busy&&Get().ready;}),"turn completes without stuck busy state");
        const auto trace=Read(root/"trace");
        Check(trace.find(json::Quote(prompt+(backend==Backend::DeepSeek?"\n":"")))!=std::string::npos,"Persian multiline task reaches child unchanged");
        if(backend==Backend::Claude) Check(trace.find("--append-system-prompt-file")!=std::string::npos,"Claude instruction file argument is sent");
        if(backend==Backend::OpenCode) {
            Check(trace.find("ENV ")!=std::string::npos&&trace.find("jb.md")!=std::string::npos,"OpenCode gets instructions even with existing project config");
            Check(trace.find("provider/custom+model@v2")!=std::string::npos,"custom model ids survive startup without silent rewriting");
            Check(Read(root/"workspace"/"opencode.jsonc")==original,"project config is byte-for-byte unchanged");
            {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail="AI.Error.QuotaExceeded: Free usage limit reached";}
            Pump();Check(g_s.quotaHit,"simulated provider quota on stderr triggers the rotation signal");
            {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail.clear();}
            g_s.quotaHit=false;
            for (const char* harmless : {"INFO quota remaining: 100", "INFO rate limit policy loaded", "usage limit: disabled", "ERROR disk quota exceeded"}) {
                {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail=harmless;}
                Pump();Check(!g_s.quotaHit,"ordinary quota configuration and disk failures do not rotate the network");
                g_s.quotaHit=false;
            }
            for (const char* failure : {"AI.Error.QuotaExceeded: Free usage limit reached", "ERROR rate_limit_exceeded", "ERROR: Rate limit reached", "ERROR insufficient_quota"}) {
                {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail=failure;}
                Pump();Check(g_s.quotaHit,"explicit provider limit errors remain detectable");
                g_s.quotaHit=false;
            }
            {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail="ERROR Free us";}
            Pump();Check(!g_s.quotaHit,"incomplete stderr error does not trigger prematurely");
            {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail+="age limit reached";}
            Pump();Check(g_s.quotaHit,"stderr error split between reads remains detectable");
            {std::lock_guard<std::mutex> lock(g_p->m);g_p->errTail.clear();}
            g_s.quotaHit=false;
            const auto oldLog=g_logPath;const auto oldOffset=g_logOffset;const auto oldCarry=g_logCarry;
            g_logCarry.clear();
            g_logPath=(root/"quota-fixture.log").string();
            std::ofstream(g_logPath)<<"old Free usage limit reached\n";
            g_logOffset=(long long)fs::file_size(g_logPath);Pump();
            Check(!g_s.quotaHit,"quota messages from before launch are ignored");
            std::ofstream(g_logPath,std::ios::app)<<"AI.Error.QuotaExceeded: Free usage limit reached\n";
            Pump();Check(g_s.quotaHit,"new provider log quota triggers the same rotation signal");
            g_s.quotaHit=false;
            std::ofstream(g_logPath,std::ios::app)<<"INFO quota remaining: 100\n";
            Pump();Check(!g_s.quotaHit,"informational log quota does not trigger recovery");
            g_s.quotaHit=false;
            std::ofstream(g_logPath,std::ios::app)<<"ERROR Free us";
            Pump();Check(!g_s.quotaHit,"partial log error waits for the rest of its text");
            std::ofstream(g_logPath,std::ios::app)<<"age limit reached\n";
            Pump();Check(g_s.quotaHit,"log error split across two frames is not lost");
            g_s.quotaHit=false;
            std::ofstream(g_logPath,std::ios::trunc)<<"ERROR Free usage limit reached\n";
            Pump();Check(g_s.quotaHit,"truncated log is scanned again from its beginning");
            g_s.quotaHit=false;
            std::ofstream(g_logPath,std::ios::app)<<std::string(200000,'x')<<"\nINFO quota remaining: 100\n";
            Pump();Check(!g_s.quotaHit && g_logOffset==(long long)fs::file_size(g_logPath),"large informational logs are drained without a false quota error");
            std::ofstream(g_logPath,std::ios::app)<<std::string(16380,'x')<<"\nERROR rate_limit_exceeded\n";
            Pump();Check(g_s.quotaHit,"error crossing a log read buffer is found within the same frame");
            g_logPath=oldLog;g_logOffset=oldOffset;g_logCarry=oldCarry;
        }
        if(backend==Backend::Antigravity) Check(trace.find("\\\"append\\\"")==std::string::npos&&trace.find("\"append\":")!=std::string::npos,"Antigravity session gets appended metadata");
        if(backend==Backend::DeepSeek) {
            Check(trace.find("--patch")<trace.find("--json")&&fs::exists(g_dshPatch),"DeepSeek launcher receives patch before app arguments");
            Send("next");Check(Until([]{return !Get().busy&&Get().ready;}),"DeepSeek second turn resumes");
            Check(Read(root/"trace").find("\"opaque session $literal\"")!=std::string::npos,"opaque session id survives argument quoting");
            size_t before=g_s.msgs.size();Send("image",{Attachment{{1,2,3},"image/png"}});
            Check(g_s.msgs.size()==before+1&&g_s.msgs.back().error,"unsupported image is reported without fake delivery");
            Send("FAIL_TEST");Check(Until([]{return !Get().busy&&Get().ready;}),"failed DeepSeek child leaves chat retryable");
            bool errorSeen=false;for(const auto& msg:g_s.msgs)if(msg.error&&msg.text.find("code 7")!=std::string::npos)errorSeen=true;
            Check(errorSeen,"DeepSeek nonzero exit is visible");
            Send("stop-test");Stop();Check(Until([]{return !Get().running;}),"Stop never resurrects a DeepSeek chat");
        }
        Shutdown();
        Check(!g_p&&!g_s.running,"shutdown joins readers and releases process");
    }
    std::ofstream(root/"trace",std::ios::trunc).close();
    Options recovery;recovery.backend=Backend::OpenCode;recovery.cwd=(root/"workspace").string();
    Check(Start(recovery,error) && Until([]{return Get().ready;}) && UnusedAcpSession(),"open an unused session for network recovery");
    Stop(true);Check(Until([]{return !Get().running;}),"network recovery stops the old agent");
    Check(Read(root/"trace").find("session/delete")==std::string::npos,"network recovery never deletes the session it will resume");
    Shutdown();
#ifndef _WIN32
    platform::Process dead;std::string spawnError;
    Check(platform::Spawn("/bin/sh","exit 0",root.string(),dead,spawnError),"spawn closed-input fixture");
    platform::Wait(dead,1000);
    Check(!platform::WriteAll(dead,"x",1),"closed pipe reports false without SIGPIPE killing the GUI");
    platform::CloseAll(dead);
    const std::string literal=u8"فارسی space ' \" $(printf WRONG) `printf WRONG`";
    std::string echoed;platform::RunCapture("printf %s "+platform::QuoteArg(literal),echoed);
    Check(echoed==literal,"Linux path arguments cannot expand shell substitutions");
#endif
    Options invalid;invalid.backend=Backend::OpenCode;invalid.cwd=(root/"missing").string();
    Check(!Start(invalid,error)&&!g_s.running&&!g_s.ready,"invalid working folder cannot leave stale ready state");
    Shutdown();
    if(!g_dshPatch.empty()){std::error_code ec;fs::remove(g_dshPatch,ec);}
    fs::remove_all(root);
    std::cout<<"session_checks="<<checks<<" failures="<<failures<<std::endl;
    return failures?1:0;
}
