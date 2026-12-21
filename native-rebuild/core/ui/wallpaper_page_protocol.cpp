#include "core/ui/wallpaper_page_protocol.h"
#include "core/wallpaper/wallpaper_id_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <charconv>
#include <set>
#include <stdexcept>
namespace lume::ui {
namespace {
std::string WideToUtf8(std::wstring_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i=0;i<input.size();++i) {
        std::uint32_t cp=static_cast<std::uint32_t>(input[i]);
        if (cp>=0xD800&&cp<=0xDBFF) {
            if (i+1>=input.size()) return {};
            const std::uint32_t low=static_cast<std::uint32_t>(input[++i]);
            if (low<0xDC00||low>0xDFFF) return {};
            cp=0x10000+((cp-0xD800)<<10)+(low-0xDC00);
        } else if (cp>=0xDC00&&cp<=0xDFFF) return {};
        if (cp<0x80) out.push_back(static_cast<char>(cp));
        else if (cp<0x800) {
            out.push_back(static_cast<char>(0xC0|(cp>>6)));
            out.push_back(static_cast<char>(0x80|(cp&0x3F)));
        } else if (cp<0x10000) {
            out.push_back(static_cast<char>(0xE0|(cp>>12)));
            out.push_back(static_cast<char>(0x80|((cp>>6)&0x3F)));
            out.push_back(static_cast<char>(0x80|(cp&0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0|(cp>>18)));
            out.push_back(static_cast<char>(0x80|((cp>>12)&0x3F)));
            out.push_back(static_cast<char>(0x80|((cp>>6)&0x3F)));
            out.push_back(static_cast<char>(0x80|(cp&0x3F)));
        }
    }
    return out;
}
}
bool ValidWallpaperTime(std::string_view time) noexcept {
    return time.size()==5&&time[2]==':'&&time[0]>='0'&&time[0]<='2'&&time[1]>='0'&&time[1]<='9'&&
        time[3]>='0'&&time[3]<='5'&&time[4]>='0'&&time[4]<='9'&&(time[0]!='2'||time[1]<='3');
}
bool ValidWallpaperId(std::string_view id) noexcept {
    return lume::wallpaper::IsSafeWallpaperId(id);
}
std::optional<WallpaperPageCommand> ParseWallpaperPageJson(std::wstring_view input) noexcept {
    if(input.empty()||input.size()>4096)return {};
    try {
        const auto text=WideToUtf8(input);
        if(text.empty())return {};
        using Json=nlohmann::json;
        std::set<std::string> keys;
        const auto value=Json::parse(text,[&](int depth,Json::parse_event_t event,Json& parsed){
            if(depth>1)throw std::runtime_error("nested wallpaper command");
            if(event==Json::parse_event_t::key&&!keys.insert(parsed.get<std::string>()).second)
                throw std::runtime_error("duplicate wallpaper key");
            return true;
        });
        if(!value.is_object()||!value.contains("version")||!value["version"].is_number_integer()||
            value["version"]!=1||value.value("scope",std::string{})!="wallpaper"||
            !value.contains("action")||!value["action"].is_string())return {};
        const auto name=value["action"].get<std::string>();
        WallpaperPageCommand command;
        bool hasId=false,hasDisplay=false,hasValue=false,hasTime=false,hasIndex=false,hasName=false,hasKeys=false;
        if(name=="snapshot")command.action=WallpaperAction::Snapshot;
        else if(name=="refresh")command.action=WallpaperAction::Refresh;
        else if(name=="refreshVideos")command.action=WallpaperAction::RefreshVideos;
        else if(name=="import")command.action=WallpaperAction::Import;
        else if(name=="scanWorkshop")command.action=WallpaperAction::ScanWorkshop;
        else if(name=="scheduleAdd"){command.action=WallpaperAction::ScheduleAdd;hasId=hasTime=true;}
        else if(name=="scheduleRemove"){command.action=WallpaperAction::ScheduleRemove;hasTime=true;}
        else if(name=="scheduleEnabled"){command.action=WallpaperAction::ScheduleEnabled;hasValue=true;}
        else if(name=="playlistAdd"){command.action=WallpaperAction::PlaylistAdd;hasId=true;}
        else if(name=="playlistRemove"){command.action=WallpaperAction::PlaylistRemove;hasId=true;}
        else if(name=="playlistMove"){command.action=WallpaperAction::PlaylistMove;hasId=hasIndex=true;}
        else if(name=="playlistInsert"){command.action=WallpaperAction::PlaylistInsert;hasId=hasIndex=true;}
        else if(name=="playlistConfig"){
            command.action=WallpaperAction::PlaylistConfig;
            hasTime=hasName=true;
            if(!value.contains("delay")||!value["delay"].is_number_integer()||value["delay"]<1||value["delay"]>1440||
                !value.contains("enabled")||!value["enabled"].is_boolean())return {};
            command.number=value["delay"].get<int>();
            command.flag=value["enabled"].get<bool>();
            command.mode=value.value("mode",std::string{});
            command.order=value.value("order",std::string{});
            if(command.mode!="timer"&&command.mode!="daily")return {};
            if(command.order!="sorted"&&command.order!="random"&&command.order!="shuffle")return {};
        }
        else if(name=="playlistNew"){command.action=WallpaperAction::PlaylistNew;hasName=true;}
        else if(name=="playlistDuration"){command.action=WallpaperAction::PlaylistDuration;hasId=hasValue=true;}
        else if(name=="playlistPrevious")command.action=WallpaperAction::PlaylistPrevious;
        else if(name=="playlistNext")command.action=WallpaperAction::PlaylistNext;
        else if(name=="playlistClear")command.action=WallpaperAction::PlaylistClear;
        else if(name=="playlistDelay"){command.action=WallpaperAction::PlaylistDelay;hasValue=true;}
        else if(name=="playlistOrder"){command.action=WallpaperAction::PlaylistOrder;hasValue=true;}
        else if(name=="playlistEnabled"){command.action=WallpaperAction::PlaylistEnabled;hasValue=true;}
        else if(name=="playlistLoad"){command.action=WallpaperAction::PlaylistLoad;hasName=true;}
        else if(name=="playlistSave"){command.action=WallpaperAction::PlaylistSave;hasName=hasKeys=true;}
        else if(name=="playlistSaved")command.action=WallpaperAction::PlaylistSaved;
        else if(name=="playlistDelete"){command.action=WallpaperAction::PlaylistDelete;hasName=true;}
        else if(name=="stopAll")command.action=WallpaperAction::StopAll;
        else if(name=="cancel")command.action=WallpaperAction::Cancel;
        else if(name=="preview"){command.action=WallpaperAction::Preview;hasId=true;}
        else if(name=="endPreview")command.action=WallpaperAction::EndPreview;
        else if(name=="download"){command.action=WallpaperAction::Download;hasId=true;}
        else if(name=="remove"){command.action=WallpaperAction::Remove;hasId=true;}
        else if(name=="apply"){command.action=WallpaperAction::Apply;hasId=hasDisplay=true;}
        else if(name=="applyAll"){command.action=WallpaperAction::ApplyAll;hasId=true;}
        else if(name=="like"){command.action=WallpaperAction::Like;hasId=hasValue=true;}
        else if(name=="stats"){command.action=WallpaperAction::Stats;hasId=true;}
        else if(name=="endStats")command.action=WallpaperAction::EndStats;
        else if(name=="pause"){command.action=WallpaperAction::Pause;hasDisplay=true;}
        else if(name=="resume"){command.action=WallpaperAction::Resume;hasDisplay=true;}
        else if(name=="stop"){command.action=WallpaperAction::Stop;hasDisplay=true;}
        else if(name=="fit"){command.action=WallpaperAction::Fit;hasDisplay=hasValue=true;}
        else if(name=="volume"){command.action=WallpaperAction::Volume;hasDisplay=hasValue=true;}
        else if(name=="pauseFullscreen"){command.action=WallpaperAction::PauseFullscreen;hasValue=true;}
        else return {};
        if(value.size()!=3+static_cast<std::size_t>(hasId)+hasDisplay+hasValue+hasTime+hasIndex+hasName+hasKeys+
            (command.action==WallpaperAction::PlaylistConfig?4:0))return {};
        if(hasId) {
            if(!value.contains("id")||!value["id"].is_string())return {};
            command.id=value["id"].get<std::string>();
            if(!ValidWallpaperId(command.id))return {};
        }
        if(hasDisplay) {
            if(!value.contains("display")||!value["display"].is_string())return {};
            const auto display=value["display"].get<std::string>();
            if(display.empty()||display.front()=='0'||display.size()>20)return {};
            const auto parsed=std::from_chars(display.data(),display.data()+display.size(),command.display);
            if(parsed.ec!=std::errc{}||parsed.ptr!=display.data()+display.size()||!command.display)return {};
        }
        if(hasTime) {
            if(!value.contains("time")||!value["time"].is_string())return {};
            command.time=value["time"].get<std::string>();
            if(!ValidWallpaperTime(command.time))return {};
        }
        if(hasIndex) {
            if(!value.contains("index")||!value["index"].is_number_integer()||
                value["index"]<0||value["index"]>63)return {};
            command.index=value["index"].get<int>();
        }
        if(hasName) {
            if(!value.contains("name")||!value["name"].is_string())return {};
            command.name=value["name"].get<std::string>();
            if(command.name.empty()||command.name.size()>256)return {};
            if((command.action==WallpaperAction::PlaylistNew||command.action==WallpaperAction::PlaylistSave)
                &&command.name.size()>128)return {};
            for(const unsigned char c:command.name)if(c<0x20)return {};
        }
        if(hasKeys) {
            if(!value.contains("keys")||!value["keys"].is_string())return {};
            command.keys=value["keys"].get<std::string>();
            if(command.keys.size()>64)return {};
            if(!command.keys.empty()) {
                int parts=0,digits=0;
                for(const char c:command.keys) {
                    if(c==',') { if(!digits||parts>=3)return {}; ++parts; digits=0; }
                    else if(c>='0'&&c<='9') { if(++digits>3)return {}; }
                    else return {};
                }
                if(!digits)return {};
            }
        }
        if(hasValue) {
            if(!value.contains("value"))return {};
            if(command.action==WallpaperAction::Volume) {
                if(!value["value"].is_number_integer()||value["value"]<0||value["value"]>100)return {};
                command.volume=value["value"].get<int>();
            } else if(command.action==WallpaperAction::PlaylistDelay||command.action==WallpaperAction::PlaylistDuration) {
                const int minimum=command.action==WallpaperAction::PlaylistDuration?0:1;
                if(!value["value"].is_number_integer()||value["value"]<minimum||value["value"]>1440)return {};
                command.number=value["value"].get<int>();
            } else if(command.action==WallpaperAction::PlaylistOrder) {
                if(!value["value"].is_string())return {};
                const auto order=value["value"].get<std::string>();
                if(order!="sorted"&&order!="random")return {};
                command.order=order;
            } else if(command.action==WallpaperAction::Fit) {
                if(!value["value"].is_string())return {};
                const auto fit=value["value"].get<std::string>();
                if(fit!="cover"&&fit!="contain")return {};
                command.flag=fit=="cover";
            } else {
                if(!value["value"].is_boolean())return {};
                command.flag=value["value"].get<bool>();
            }
        }
        return command;
    }catch(...){return {};}
}
}
