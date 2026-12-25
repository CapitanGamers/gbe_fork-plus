#ifndef STEAMEM_SETTINGS_H
#define STEAMEM_SETTINGS_H
#include "net/steamem_relay.h"
namespace eosr { namespace steamem {
std::string settings_directory();
std::string peers_path();
struct live_settings {
    bool lan;
    std::string mode;
    relay_config relay;
    std::vector<platform::endpoint> peers;
    live_settings() : lan(true),mode("direct") {}
};
live_settings read_settings();
} }
#endif
