#include "platform/windows/lx_sync_runner.h"
#include "platform/windows/lx_sync_folder.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

using lume::platform::windows::LxSyncRunner;
using lume::platform::windows::LxSyncEvent;
using Json=nlohmann::json;
void Expect(bool value,const char* message) {
    if(!value){std::cerr<<"FAIL "<<message<<'\n';std::exit(1);}
}
std::deque<LxSyncEvent> Run(LxSyncRunner& runner,const std::filesystem::path& script) {
    Expect(runner.Start(script.wstring(),L"C:\\",L"--lyrics-only"),"bundled interpreter starts without PATH");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(runner.Running()&&std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Expect(!runner.Running(),"child exits");
    return runner.Drain();
}
int main() {
    SetEnvironmentVariableW(L"PATH",L"");
    const auto root=std::filesystem::temp_directory_path()/(L"lume-lx-runner-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(root);
    const auto registryKey=L"Software\\Lume\\Tests\\LXSync-"+std::to_wstring(GetCurrentProcessId());
    using lume::platform::windows::LxSyncFolder;
    const LxSyncFolder folder(registryKey);
    Expect(folder.Read().empty(),"first use has no remembered folder");
    const auto musicFolder=root/L"\u97f3\u4e50 # folder";
    std::filesystem::create_directory(musicFolder);
    Expect(folder.Save(musicFolder.wstring()),"selected Unicode folder saves");
    Expect(LxSyncFolder(registryKey).Read()==musicFolder.wstring(),"new instance restores the folder after restart");
    Expect(!folder.Save((root/L"missing").wstring())&&folder.Read()==musicFolder.wstring(),"invalid selection preserves saved folder");
    Expect(folder.Save(root.wstring())&&folder.Read()==root.wstring(),"explicit replacement updates default folder");
    Expect(folder.Save(musicFolder.wstring()),"restore removable directory fixture");
    std::filesystem::remove(musicFolder);
    Expect(folder.Read().empty(),"removed folder requires another picker");
    Expect(RegDeleteKeyW(HKEY_CURRENT_USER,registryKey.c_str())==ERROR_SUCCESS,"test registry cleaned");
    const auto script=root/L"中文 # helper.py";
    LxSyncRunner runner([]{});
    {
        std::ofstream out(script);
        out<<"import sys,json\nassert sys.argv[sys.argv.index('--out')+1]=='C:\\\\'\n"
            "assert '--lyrics-only' in sys.argv\nprint('LVP '+json.dumps(dict(stage='lyrics',done=1,total=2)))\n"
            "print('LVEND '+json.dumps(dict(ok=0,skip=2,total=2,lyrics=dict(saved=1,missing=1),"
            "details=[dict(title='Song',reason='lyric-missing')])))\n";
    }
    auto events=Run(runner,script);
    Expect(events.size()==2&&events.front().stage=="lyrics"&&!events.front().finished,"progress precedes completion");
    Expect(events.back().finished&&!events.back().failed,"successful child completion");
    auto result=Json::parse(events.back().summary);
    Expect(result["lyrics"]["saved"]==1&&result["lyrics"]["failed"]==0&&result["details"].size()==1,"partial lyric result survives native boundary");
    {std::ofstream out(script);out<<"import json\nprint('LVLISTS '+json.dumps(dict(lists=[dict(id='list'+str(i),name='x'*150,songs=1) for i in range(100)])))\n";}
    events=Run(runner,script);
    Expect(events.size()==1&&Json::parse(events.front().lists)["lists"].size()==100,"large playlist lists are not silently dropped");
    {std::ofstream out(script);out<<"print('LVLISTS {\"lists\":[],\"error\":\"missing-lx-db\"}')\n";}
    events=Run(runner,script);
    Expect(events.size()==1&&events.front().failed&&!events.front().lists.empty(),"repeat run preserves list errors");
    {std::ofstream out(script);out<<"print('LVEND {\"lyrics\":{\"saved\":-1}}')\n";}
    events=Run(runner,script);
    Expect(events.size()==1&&events.front().failed&&events.front().error=="sync-incomplete","malformed counts cannot report success");
    runner.Stop();
    std::filesystem::remove_all(root);
    std::cout<<"PASS bundled isolated Python, paths, repeat runs and partial results\n";
}
