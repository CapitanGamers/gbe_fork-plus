#include "net/steamem_relay.h"
#include "platform/rng.h"
#include "common/byte_buffer.h"
#include <thread>

namespace eosr { namespace steamem {
namespace {
struct client {
    platform::socket tcp;
    std::string id,room;
    std::vector<u8> nonce,cookie,key,input,output;
    platform::endpoint udp;
    replay_window udp_seen;
    u64 udp_sequence;
    bool active,dead;
    std::chrono::steady_clock::time_point last_seen,started;
    client() : udp_sequence(0),active(false),dead(false),last_seen(std::chrono::steady_clock::now()),started(last_seen) {}
};
bool emit(client& c,u8 type,const std::string& peer,const std::vector<u8>& data) {
    if(!relay_queue(c.output,relay_pack(type,peer,data))) { c.dead=true; return false; }
    return true;
}
bool valid_id(const std::string& id) {
    if(id.size()!=32) return false;
    return id.find_first_not_of("0123456789abcdef")==std::string::npos;
}
}
int run_relay_server(const platform::endpoint& address,const std::string& key) {
    if(key.size()<32||key.size()>256||!platform::net_init()) return 2;
    platform::socket listener,udp;
    if(!listener.open_tcp()||!listener.set_reuseaddr(true)||!listener.bind(address)||!listener.listen(32)||
       !listener.set_nonblocking(true)||!udp.open_udp()||!udp.bind(address)||!udp.set_nonblocking(true)) return 3;
    std::vector<std::unique_ptr<client> > clients;
    for(;;) {
        const auto now=std::chrono::steady_clock::now();
        for(unsigned budget=0;budget<8 && clients.size()<64;++budget) {
            std::unique_ptr<client> c(new client()); platform::endpoint remote;
            if(!listener.accept(c->tcp,remote)) break;
            if(!c->tcp.set_nonblocking(true)) continue;
            c->nonce.resize(32); c->cookie.resize(16);
            if(!platform::random_bytes(c->nonce.data(),32)||!platform::random_bytes(c->cookie.data(),16)) continue;
            c->key=relay_mac(key,"udp",c->nonce);
            std::vector<u8> challenge_data=c->nonce,proof=relay_mac(key,"server",c->nonce);
            challenge_data.insert(challenge_data.end(),proof.begin(),proof.end());
            emit(*c,challenge,"",challenge_data); clients.push_back(std::move(c));
        }
        for(std::size_t i=0;i<clients.size();++i) {
            client& c=*clients[i];
            if(c.dead) continue;
            if(!relay_flush(c.tcp,c.output)||!relay_read(c.tcp,c.input)) { c.dead=true; continue; }
            std::vector<u8> frame;
            for(unsigned budget=0;budget<64;++budget) {
                int st=relay_take(c.input,frame); if(!st) break;
                relay_message m;
                if(st<0||!relay_unpack(frame,m)) { c.dead=true; break; }
                c.last_seen=now;
                if(!c.active) {
                    byte_reader r(m.data.data(),m.data.size()); std::string room; std::vector<u8> proof;
                    if(m.type!=registration||!valid_id(m.peer)||!r.get_string(room)||room.size()!=64||
                       !r.get_bytes(proof)||!r.at_end()||!relay_equal(proof,relay_auth(key,c.nonce,room,m.peer))) {
                        c.dead=true; break;
                    }
                    bool duplicate=false;
                    for(std::size_t j=0;j<clients.size();++j)
                        if(j!=i && !clients[j]->dead&&clients[j]->active&&clients[j]->room==room&&clients[j]->id==m.peer) duplicate=true;
                    if(duplicate) { c.dead=true; break; }
                    c.active=true; c.room=room; c.id=m.peer; emit(c,welcome,"",c.cookie);
                    for(std::size_t j=0;j<clients.size();++j) {
                        client& other=*clients[j];
                        if(j==i||!other.active||other.dead||other.room!=c.room) continue;
                        emit(other,joined,c.id,{}); emit(c,joined,other.id,{});
                    }
                } else if(m.type==ping) emit(c,ping,"",{});
                else if(m.type==handshake||m.type==stream) {
                    for(std::size_t j=0;j<clients.size();++j) {
                        client& other=*clients[j];
                        if(other.active&&!other.dead&&other.room==c.room&&other.id==m.peer&&j!=i) {
                            emit(other,m.type,c.id,m.data); break;
                        }
                    }
                } else { c.dead=true; break; }
            }
            if(now-c.last_seen>std::chrono::seconds(15)||(!c.active&&now-c.started>std::chrono::seconds(5))) c.dead=true;
            if(!c.dead&&!relay_flush(c.tcp,c.output)) c.dead=true;
        }
        for(unsigned budget=0;budget<128;++budget) {
            u8 b[4096]; platform::endpoint from; int n=udp.recv_from(b,sizeof(b),from); if(n<=0) break;
            std::vector<u8> packet(b,b+n),cookie,body;
            byte_reader r(packet.data(),packet.size());
            if(!r.get_bytes(cookie)||cookie.size()!=16) continue;
            for(std::size_t i=0;i<clients.size();++i) {
                client& c=*clients[i];
                if(!c.active||c.dead||!relay_equal(cookie,c.cookie)) continue;
                u64 seq=0; relay_message m;
                if(!relay_udp_open(packet,c.key,seq,body)||!c.udp_seen.accept(seq)||!relay_unpack(body,m)) break;
                c.udp=from;
                if(m.type==datagram&&m.data.size()<=3000) {
                    for(std::size_t j=0;j<clients.size();++j) {
                        client& target=*clients[j];
                        if(i==j||target.dead||!target.active||target.room!=c.room||target.id!=m.peer||!target.udp.port) continue;
                        const std::vector<u8> out=relay_udp(target.cookie,target.key,++target.udp_sequence,
                                                           relay_pack(datagram,c.id,m.data));
                        udp.send_to(out.data(),out.size(),target.udp); break;
                    }
                }
                break;
            }
        }
        for(std::size_t i=0;i<clients.size();) {
            if(!clients[i]->dead) { ++i; continue; }
            const std::string room=clients[i]->room,id=clients[i]->id;
            if(clients[i]->active) for(std::size_t j=0;j<clients.size();++j)
                if(i!=j&&!clients[j]->dead&&clients[j]->active&&clients[j]->room==room) emit(*clients[j],left,id,{});
            clients.erase(clients.begin()+i);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
} }
