#include "core/ui/wallpaper_page_protocol.h"
#include "core/wallpaper/catalog.h"
#include "core/wallpaper/wallpaper_id_policy.h"
#include <cstdlib>
#include <iostream>
using namespace lume::ui;
namespace {
void Expect(bool value,const char* why) {
    if(!value){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}
}
}
int main() {
    const auto videos=ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"refreshVideos"})");
    Expect(videos&&videos->action==WallpaperAction::RefreshVideos,"video catalog refresh is explicit and carries no source URL");
    const auto apply=ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"apply","id":"local-12_a","display":"18446744073709551615"})");
    Expect(apply&&apply->action==WallpaperAction::Apply&&apply->id=="local-12_a"&&apply->display==UINT64_MAX,
        "accept an internal media id and a canonical uint64 monitor id");
    const auto volume=ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"volume","display":"1","value":0})");
    Expect(volume&&volume->volume==0,"muted default is a valid explicit setting");
    const auto fit=ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"fit","display":"1","value":"cover"})");
    Expect(fit&&fit->flag,"original cover crop");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"preview","id":"local-a"})").has_value(),
        "preview leases require a library or catalog id, not a path");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"endPreview"})").has_value(),
        "preview release is explicit");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"stats","id":"official-a"})").has_value(),
        "public engagement selects a safe official ID");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"endStats"})").has_value(),
        "leaving detail cancels selected engagement");
    const auto like=ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"like","id":"official-a","value":true})");
    Expect(like&&like->id=="official-a"&&like->flag,"favorites declare an explicit desired value");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"applyAll","id":"official-a"})").has_value(),
        "all-display application accepts only an internal media ID");
    const auto scheduleAdd=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"08:05","id":"we-1214148605"})");
    Expect(scheduleAdd&&scheduleAdd->action==WallpaperAction::ScheduleAdd&&scheduleAdd->time=="08:05"&&
        scheduleAdd->id=="we-1214148605","schedule entries carry a minute time and workshop id");
    const auto scheduleRemove=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"scheduleRemove","time":"23:59"})");
    Expect(scheduleRemove&&scheduleRemove->action==WallpaperAction::ScheduleRemove&&scheduleRemove->time=="23:59",
        "schedule removal selects an exact minute");
    const auto scheduleEnabled=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"scheduleEnabled","value":true})");
    Expect(scheduleEnabled&&scheduleEnabled->action==WallpaperAction::ScheduleEnabled&&scheduleEnabled->flag,
        "schedule enable is an explicit boolean");
    const auto playlistAdd=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistAdd","id":"we-1214148605"})");
    Expect(playlistAdd&&playlistAdd->action==WallpaperAction::PlaylistAdd&&playlistAdd->id=="we-1214148605",
        "playlist entries carry a workshop id");
    const auto playlistMove=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistMove","id":"we-1214148605","index":3})");
    Expect(playlistMove&&playlistMove->action==WallpaperAction::PlaylistMove&&playlistMove->index==3,
        "playlist reorder accepts a bounded target index");
    for(const auto* input:{
        LR"({"version":1,"scope":"wallpaper","action":"playlistNew","name":"demo"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistNext"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistPrevious"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistInsert","id":"we-2","index":0})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDuration","id":"we-2","value":0})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDuration","id":"we-2","value":1440})"})
        Expect(ParseWallpaperPageJson(input).has_value(),"playlist controls and per-item minutes");
    const auto config=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistConfig","name":"mix","mode":"daily","time":"23:59","order":"shuffle","delay":1440,"enabled":true})");
    Expect(config&&config->action==WallpaperAction::PlaylistConfig&&config->time=="23:59"&&config->number==1440&&
        config->flag&&config->order=="shuffle"&&config->name=="mix"&&config->mode=="daily","playlist configuration");
    const auto playlistDelay=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistDelay","value":5})");
    Expect(playlistDelay&&playlistDelay->action==WallpaperAction::PlaylistDelay&&playlistDelay->number==5,
        "playlist interval is in minutes");
    const auto playlistOrder=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistOrder","value":"random"})");
    Expect(playlistOrder&&playlistOrder->action==WallpaperAction::PlaylistOrder&&playlistOrder->order=="random",
        "playlist order accepts sorted and random");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"playlistClear"})").has_value(),
        "playlist clear needs no fields");
    const auto playlistLoad=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistLoad","name":"1"})");
    Expect(playlistLoad&&playlistLoad->action==WallpaperAction::PlaylistLoad&&playlistLoad->name=="1",
        "playlist load selects a saved playlist by name");
    const auto playlistSave=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"playlistSave","name":"1","keys":"18,79"})");
    Expect(playlistSave&&playlistSave->action==WallpaperAction::PlaylistSave&&
        playlistSave->name=="1"&&playlistSave->keys=="18,79",
        "playlist save carries a name and a hotkey key list");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"playlistSaved"})").has_value(),
        "saved playlist listing needs no fields");
    Expect(ParseWallpaperPageJson(LR"({"version":1,"scope":"wallpaper","action":"playlistDelete","name":"1"})").has_value(),
        "saved playlist delete selects a name");
    Expect(lume::wallpaper::IsSafeWallpaperId("official.v2")&&ValidWallpaperId("official.v2"),
        "catalog and page protocol share the same safe ID policy");
    const auto dotted=ParseWallpaperPageJson(
        LR"({"version":1,"scope":"wallpaper","action":"download","id":"official.v2"})");
    Expect(dotted&&dotted->id=="official.v2",
        "page commands accept every ID accepted by the catalog");
    for(const auto* input:{
        LR"({"version":1,"scope":"wallpaper","action":"apply","id":"../elsewhere","display":"1"})",
        LR"({"version":1,"scope":"wallpaper","action":"apply","id":"ok","display":"01"})",
        LR"({"version":1,"scope":"wallpaper","action":"apply","id":"ok","display":"18446744073709551616"})",
        LR"({"version":1,"scope":"wallpaper","action":"apply","id":"ok","display":"0"})",
        LR"({"version":1,"scope":"wallpaper","action":"volume","display":"1","value":101})",
        LR"({"version":1,"scope":"wallpaper","action":"volume","display":"1","value":1.5})",
        LR"({"version":1,"scope":"wallpaper","action":"download","id":"ok","url":"https://elsewhere/video"})",
        LR"({"version":1,"scope":"wallpaper","action":"import","path":"C:/private"})",
        LR"({"version":1,"scope":"wallpaper","action":"refreshVideos","url":"https://elsewhere/manifest.json"})",
        LR"({"version":1,"scope":"wallpaper","action":"stopAll","action":"import"})",
        LR"({"version":2,"scope":"wallpaper","action":"snapshot"})",
        LR"({"version":1,"scope":"wallpaper","action":"snapshot","nested":{}})",
        LR"({"version":1,"scope":"wallpaper","action":"pauseFullscreen","value":1})",
        LR"({"version":1,"scope":"wallpaper","action":"like","id":"official-a","value":1})",
        LR"({"version":1,"scope":"wallpaper","action":"stats","id":"../x"})",
        LR"({"version":1,"scope":"wallpaper","action":"stats","id":"official-a","bearer":"secret"})",
        LR"({"version":1,"scope":"wallpaper","action":"endStats","id":"official-a"})",
        LR"({"version":1,"scope":"wallpaper","action":"applyAll","id":"official-a","displays":["1"]})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"24:00","id":"we-1"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"8:05","id":"we-1"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"08:60","id":"we-1"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"08:05"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleAdd","time":"08:05","id":"../x"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleRemove","time":"08:05","id":"we-1"})",
        LR"({"version":1,"scope":"wallpaper","action":"scheduleEnabled","value":1})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistConfig","name":"mix","mode":"daily","time":"24:00","order":"shuffle","delay":30,"enabled":true})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistConfig","name":"mix","mode":"timer","time":"10:00","order":"shuffle","delay":0,"enabled":false})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistConfig","name":"mix","mode":"timer","time":"10:00","order":"other","delay":5,"enabled":true})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistConfig","name":"mix","mode":"daily","time":"10:00","order":"sorted","delay":5,"enabled":1})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistNew","name":""})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistInsert","id":"we-1","index":64})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDuration","id":"we-2","value":-1})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDuration","id":"we-2","value":1441})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDuration","value":3})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistAdd","id":"../x"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistMove","id":"we-1","index":64})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistMove","id":"we-1","index":-1})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDelay","value":0})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDelay","value":1441})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistOrder","value":"shuffle"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistEnabled","value":1})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistClear","id":"we-1"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistLoad"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistLoad","name":""})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistSave"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistSave","name":"1"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistSave","name":"1","keys":"18,x"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistDelete"})",
        LR"({"version":1,"scope":"wallpaper","action":"playlistSaved","id":"we-1"})",
        LR"(["wallpaper","snapshot"])"}) {
        Expect(!ParseWallpaperPageJson(input),"reject invalid or over-capable page message");
    }
    Expect(!ParseWallpaperPageJson(std::wstring(2048,L' ')),"bounded input");
    Expect(ValidWallpaperId("official-2026_a")&&!ValidWallpaperId("bad/path")&&!ValidWallpaperId(""),"bounded opaque ids");
    return 0;
}
