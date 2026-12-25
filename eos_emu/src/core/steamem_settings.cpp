#include "core/steamem_settings.h"
#include "platform/paths.h"
#include <cstdlib>
#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace eosr { namespace steamem {
static std::string env(const char* name) { const char* p=std::getenv(name); return p?p:""; }
static std::string trim(const std::string& s) {
    const std::size_t a=s.find_first_not_of(" \t\r\n");
    return a==std::string::npos?std::string():s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);
}
std::string settings_directory() {
    std::string s=env("STEAMEM_EOS_SETTINGS_DIR"); if(!s.empty()) return s;
#ifdef _WIN32
    s=env("APPDATA"); if(!s.empty()) return s+"/SteamEM";
#else
    s=env("XDG_CONFIG_HOME"); if(!s.empty()) return s+"/SteamEM";
    s=env("HOME"); if(!s.empty()) return s+"/.config/SteamEM";
#endif
    return platform::user_data_directory()+"/steamem";
}
std::string peers_path() {
    const std::string p=env("STEAMEM_EOS_PEERS_FILE"); return p.empty()?settings_directory()+"/eos_peers.txt":p;
}
live_settings read_settings() {
    live_settings result; std::string content;
    if(platform::read_file_capped(settings_directory()+"/eos.ini",16384,content)==platform::file_read::ok) {
        std::istringstream f(content); std::string line;
        while(std::getline(f,line)) {
            line=trim(line); if(line.empty()||line[0]=='#'||line[0]==';'||line[0]=='[') continue;
            const std::size_t eq=line.find('='); if(eq==std::string::npos)continue;
            const std::string key=trim(line.substr(0,eq)),val=trim(line.substr(eq+1));
            if(key=="mode"&&(val=="direct"||val=="auto"||val=="relay")) result.mode=val;
            else if(key=="lan_discovery") result.lan=val=="1"||val=="true";
            else if(key=="relay_udp") result.relay.udp=val!="0"&&val!="false";
            else if(key=="relay") parse_endpoint(val,result.relay.address,55800);
            else if(key=="relay_key"&&val.size()>=32&&val.size()<=256) result.relay.key=val;
        }
    }
    const std::string mode=env("STEAMEM_EOS_MODE");
    if(mode=="relay"||mode=="direct"||mode=="auto") result.mode=mode;
    const std::string server=env("STEAMEM_EOS_RELAY");
    if(!server.empty()) parse_endpoint(server,result.relay.address,55800);
    const std::string key=env("STEAMEM_EOS_RELAY_KEY");
    if(!key.empty()&&key.size()>=32&&key.size()<=256) result.relay.key=key;
    const std::string auto_disc=env("STEAMEM_AUTOMATIC_DISCOVERY");
    if(auto_disc=="0"||auto_disc=="false") result.lan=false;
    else if(auto_disc=="1"||auto_disc=="true") result.lan=true;
    if(result.mode=="direct") result.relay.address=platform::endpoint();
    result.relay.only=result.mode=="relay";

    auto add_unique_peer = [&](const platform::endpoint& peer) {
        for(std::size_t i=0;i<result.peers.size();++i) {
            if(result.peers[i].ip==peer.ip && result.peers[i].port==peer.port) return;
        }
        if(result.peers.size()<64) result.peers.push_back(peer);
    };
    auto load_peer_file = [&](const std::string& path, u16 translate_port_from, u16 default_eos_port) {
        std::string text;
        if(platform::read_file_capped(path,65536,text)!=platform::file_read::ok) return;
        std::istringstream f(text); std::string line;
        while(std::getline(f,line)&&result.peers.size()<64) {
            std::string entry=trim(line.substr(0,line.find_first_of("#;")));
            if(entry.size()>=3 && static_cast<unsigned char>(entry[0])==0xEF &&
               static_cast<unsigned char>(entry[1])==0xBB && static_cast<unsigned char>(entry[2])==0xBF) {
                entry.erase(0,3);
                entry=trim(entry);
            }
            platform::endpoint peer;
            if(parse_endpoint(entry,peer,default_eos_port)) {
                if(translate_port_from!=0 && peer.port==translate_port_from) peer.port=default_eos_port;
                if(peer.port>=55790 && peer.port<=55793) peer.port=default_eos_port;
                add_unique_peer(peer);
            }
        }
    };
    const std::string sdir = settings_directory();
    load_peer_file(peers_path(), 0, 55789);
    load_peer_file(sdir+"/pros_live_peers.txt", 47584, 55789);
    load_peer_file(sdir+"/pros_peers.txt", 47584, 55789);
    load_peer_file(sdir+"/custom_broadcasts.txt", 47584, 55789);
    load_peer_file(sdir+"/epic_lan_endpoints.txt", 47584, 55789);
#ifdef _WIN32
    char exe_buf[MAX_PATH] = {};
    DWORD exe_len = GetModuleFileNameA(0, exe_buf, MAX_PATH);
    if (exe_len > 0 && exe_len < MAX_PATH) {
        std::string exe_p(exe_buf, exe_len);
        const std::size_t slash = exe_p.find_last_of("\\/");
        if (slash != std::string::npos) {
            const std::string edir = exe_p.substr(0, slash);
            load_peer_file(edir+"/eos_peers.txt", 0, 55789);
            load_peer_file(edir+"/pros_peers.txt", 47584, 55789);
            load_peer_file(edir+"/custom_broadcasts.txt", 47584, 55789);
            load_peer_file(edir+"/epic_settings/eos_peers.txt", 0, 55789);
            load_peer_file(edir+"/epic_settings/custom_broadcasts.txt", 47584, 55789);
        }
    }
#endif
    return result;
}
} }
