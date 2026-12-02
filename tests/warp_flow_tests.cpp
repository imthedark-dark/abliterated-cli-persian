// Deterministic WARP backend tests. No daemon, network, registration or installer.
#include "../backend/platform/platform.h"
#include "../chat/session.h"
#include <filesystem>
#include <deque>
#include <iostream>
#include <atomic>
#include <thread>

namespace fake_platform
{
    using namespace platform;
    std::string dataDir, failCommand;
    std::vector<std::string> commands;
    bool haveWarp=true, registered=true, connected=true;
    int connects=0, keyRotations=0, registrations=0;
    std::deque<std::string> ips;
    std::string lastIp="192.0.2.1";
    int httpFailures=0;
    std::string traceOverride;
    std::atomic<bool> blockCapture{false}, captureEntered{false};
    std::string DataDir() { return dataDir; }
    bool FileExists(const std::string&) { return false; }
    bool FindOnPath(const std::string& name,std::string& out)
    { if(name=="warp-cli" && haveWarp) {out="fixture-warp-cli";return true;}return false; }
    int RunCapture(const std::string& cmd,std::string& out,int=30000)
    {
        captureEntered=true;
        while(blockCapture)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        commands.push_back(cmd);out.clear();
        if(!failCommand.empty() && cmd.find(failCommand)!=std::string::npos) {out="simulated daemon error";return 1;}
        if(cmd.find(" registration show")!=std::string::npos)
        {out=registered?"registered":"Registration Missing";return registered?0:1;}
        if(cmd.find(" registration new")!=std::string::npos) {registered=true;++registrations;}
        if(cmd.find(" tunnel rotate-keys")!=std::string::npos)++keyRotations;
        if(cmd.find(" disconnect")!=std::string::npos)connected=false;
        if(cmd.find(" connect")!=std::string::npos) {connected=true;++connects;}
        if(cmd.find(" status")!=std::string::npos)out=connected?"Status update: Connected":"Status update: Disconnected";
        return 0;
    }
    bool HttpGet(const std::string&,const std::string& proxy,std::string& body)
    {
        if(httpFailures>0){--httpFailures;return false;}
        if(!connected || proxy!="http://127.0.0.1:40000")return false;
        if(!traceOverride.empty()){body=traceOverride;return true;}
        if(!ips.empty()){lastIp=ips.front();ips.pop_front();}
        body="ip="+lastIp+"\nwarp=on\n";return true;
    }
}
#define platform fake_platform
#include "../backend/warp/warp.cpp"
#undef platform

int main()
{
    int checks=0,failures=0;
    auto check=[&](bool ok,const char* name){++checks;if(!ok){++failures;std::cerr<<"FAIL "<<name<<'\n';}};
    const auto tmp=std::filesystem::temp_directory_path()/std::filesystem::path("abl-warp-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fake_platform::dataDir=tmp.string();
    check(warp::TraceIp("ip=192.0.2.1\nwarp=off\n").empty(),"direct traffic never verifies WARP");
    check(warp::TraceIp("ip=192.0.2.1\nwarp=on\n")=="192.0.2.1","WARP trace verifies IPv4");
    check(warp::TraceIp("ip=2001:db8::1\r\nwarp=plus\r\n")=="2001:db8::1","WARP+ trace verifies IPv6 and CRLF");
    check(warp::TraceIp("ip=<html>\nwarp=on\n").empty(),"invalid trace IP rejected");
    for(const char* invalid:{"deadbeef","999.1.2.3","192.0.2","::::","2001:db8::1::2","1.2.3.4:80"})
        check(warp::TraceIp(std::string("ip=")+invalid+"\nwarp=on\n").empty(),"malformed numeric addresses cannot verify a proxy");
    check(warp::TraceIp("ip=::ffff:192.0.2.1\nwarp=on\n")=="::ffff:192.0.2.1","valid IPv4-mapped IPv6 is accepted");
    warp::DoProbe();warp::Pump();std::string proxy;
    check(warp::GetState()==warp::State::Connected && warp::ProxyUrl(proxy),"probe verifies both daemon and proxy");
    fake_platform::registered=false;fake_platform::connected=false;
    warp::DoConnect();warp::Pump();
    check(warp::GetState()==warp::State::Connected && !warp::ExitIp().empty(),"connection publishes a verified IP");
    check(fake_platform::registrations==1,"first connection registers a missing client");
    auto find=[&](const std::string& s){for(size_t i=0;i<fake_platform::commands.size();++i)if(fake_platform::commands[i].find(s)!=std::string::npos)return i;return fake_platform::commands.size();};
    check(find("tunnel protocol set MASQUE")<find("mode proxy") && find("proxy port 40000")<find(" connect"),"compatible protocol and proxy port configured before connection");
    warp::DoConnect();warp::Pump();check(fake_platform::registrations==1,"existing registration is preserved");
    fake_platform::ips={"192.0.2.1","192.0.2.2"};
    warp::DoRotate("192.0.2.1");warp::Pump();
    check(warp::GetState()==warp::State::Connected && warp::ExitIp()=="192.0.2.2","rotation confirms an actually different exit IP");
    check(fake_platform::keyRotations==1 && fake_platform::registrations==1,"rotation retains registration and rotates tunnel keys");
    int before=fake_platform::keyRotations;
    warp::DoRotate("192.0.2.2");warp::Pump();
    check(fake_platform::keyRotations-before==4,"unchanged IP gets only four attempts");
    check(warp::GetState()==warp::State::Failed && !warp::ProxyUrl(proxy) && warp::ExitIp().empty(),"same-IP failure clears stale ready state");
    fake_platform::failCommand="tunnel protocol set MASQUE";
    warp::DoConnect();warp::Pump();
    check(warp::GetState()==warp::State::Failed && warp::Error().find("MASQUE")!=std::string::npos,"command failure reports the actual failing step");
    fake_platform::failCommand="registration show";
    int registrations=fake_platform::registrations;
    warp::DoConnect();warp::Pump();
    check(warp::GetState()==warp::State::Failed && fake_platform::registrations==registrations,"daemon errors never replace registration");
    fake_platform::failCommand.clear();fake_platform::haveWarp=false;
    warp::DoConnect();warp::Pump();
    check(warp::GetState()==warp::State::Failed && !warp::g_busyOp,"missing binary never leaves the operation stuck");
    warp::DoProbe();warp::Pump();check(warp::GetState()==warp::State::NotInstalled && !warp::WarpInstalled(),"missing binary is exposed to required setup");
    fake_platform::haveWarp=true;fake_platform::connected=true;
    warp::DoConnect();warp::Pump();
    fake_platform::connected=false;warp::DoProbe();warp::Pump();
    check(warp::GetState()==warp::State::Disconnected && !warp::ProxyUrl(proxy) && warp::ExitIp().empty(),"lost daemon connection clears stale proxy readiness");
    fake_platform::connected=true;fake_platform::traceOverride="ip=192.0.2.7\nwarp=off\n";
    warp::DoProbe();warp::Pump();check(!warp::ProxyUrl(proxy),"connected daemon with direct trace is not treated as WARP");
    fake_platform::traceOverride.clear();fake_platform::httpFailures=2;
    warp::DoConnect();warp::Pump();check(warp::GetState()==warp::State::Connected,"temporary proxy failures are retried until verified");
    fake_platform::failCommand="tunnel rotate-keys";before=fake_platform::connects;
    warp::DoRotate("192.0.2.2");warp::Pump();
    check(warp::GetState()==warp::State::Failed && fake_platform::connects==before && !warp::ProxyUrl(proxy),"failure midway through rotation prevents false reconnection");
    fake_platform::failCommand.clear();fake_platform::captureEntered=false;fake_platform::blockCapture=true;
    before=fake_platform::connects;int keysBefore=fake_platform::keyRotations;
    warp::Connect();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!fake_platform::captureEntered && std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    check(fake_platform::captureEntered && warp::Busy(),"asynchronous connection advertises its busy state");
    for(int i=0;i<100;++i){warp::Connect();warp::Probe();warp::Rotate();warp::EnsureNewIp();warp::Disconnect();}
    check(warp::GetState()==warp::State::Connecting && !warp::ProxyUrl(proxy),"overlapping operations cannot publish a premature connection");
    fake_platform::blockCapture=false;
    while(warp::Busy() && std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if(warp::Busy()){std::cerr<<"worker did not finish\n";std::_Exit(1);}
    warp::Pump();
    check(fake_platform::connects==before+1 && fake_platform::keyRotations==keysBefore,"500 overlapping requests result in only one connection operation");
    check(warp::GetState()==warp::State::Connected && warp::ProxyUrl(proxy),"completed asynchronous connection publishes verified readiness");
    std::filesystem::remove_all(tmp);
    std::cout<<"warp_backend_checks="<<checks<<" failures="<<failures<<'\n';return failures?1:0;
}
