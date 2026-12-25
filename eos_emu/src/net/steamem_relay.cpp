#include "net/steamem_relay.h"
#include "common/byte_buffer.h"
#include "common/crypto.h"
#include <algorithm>
#include <cstring>

namespace eosr { namespace steamem {
using platform::socket;
using platform::endpoint;
using platform::sock_error;
static const std::size_t max_frame = 256*1024, max_queue = 2*1024*1024;

bool parse_endpoint(const std::string& text, endpoint& out, u16 fallback) {
    const std::size_t colon=text.find(':');
    const std::string ip=text.substr(0,colon);
    u32 address=0; unsigned part=0, dots=0, digits=0;
    for(std::size_t i=0;i<=ip.size();++i) {
        if(i==ip.size() || ip[i]=='.') {
            if(!digits || part>255 || dots>3) return false;
            address=(address<<8)|part; ++dots; part=0; digits=0;
        } else {
            if(ip[i]<'0'||ip[i]>'9'||++digits>3) return false;
            part=part*10+static_cast<unsigned>(ip[i]-'0');
        }
    }
    unsigned port=fallback;
    if(colon!=std::string::npos) {
        port=0; if(colon+1==text.size()) return false;
        for(std::size_t i=colon+1;i<text.size();++i) {
            if(text[i]<'0'||text[i]>'9'||i-colon>5) return false;
            port=port*10+static_cast<unsigned>(text[i]-'0');
        }
    }
    if(dots!=4 || port==0 || port>65535 || address==0 || address>>24>=224) return false;
    out=endpoint(address,static_cast<u16>(port)); return true;
}
std::vector<u8> relay_pack(u8 type,const std::string& peer,const std::vector<u8>& data) {
    byte_writer w; w.put_u8(type); w.put_string(peer); w.put_bytes(data.data(),data.size()); return w.data();
}
bool relay_unpack(const std::vector<u8>& data,relay_message& m) {
    byte_reader r(data.data(),data.size());
    return data.size()<=max_frame && r.get_u8(m.type) && r.get_string(m.peer) && m.peer.size()<=128 &&
           r.get_bytes(m.data) && r.at_end();
}
bool relay_queue(std::vector<u8>& queue,const std::vector<u8>& frame) {
    if(frame.empty()||frame.size()>max_frame||queue.size()+frame.size()+4>max_queue) return false;
    const u32 n=static_cast<u32>(frame.size());
    for(int i=3;i>=0;--i) queue.push_back(static_cast<u8>(n>>(i*8)));
    queue.insert(queue.end(),frame.begin(),frame.end()); return true;
}
int relay_take(std::vector<u8>& input,std::vector<u8>& frame) {
    if(input.size()<4) return 0;
    u32 n=0; for(int i=0;i<4;++i) n=(n<<8)|input[i];
    if(!n||n>max_frame) return -1;
    if(input.size()<n+4) return 0;
    frame.assign(input.begin()+4,input.begin()+4+n); input.erase(input.begin(),input.begin()+4+n); return 1;
}
bool relay_flush(socket& s,std::vector<u8>& output) {
    for(unsigned budget=0; !output.empty() && budget<16; ++budget) {
        const int n=s.send(output.data(),std::min<std::size_t>(output.size(),65536));
        if(n>0) output.erase(output.begin(),output.begin()+n);
        else return n<0 && s.last_error()==sock_error::would_block;
    }
    return true;
}
bool relay_read(socket& s,std::vector<u8>& input) {
    u8 b[8192];
    for(unsigned budget=0;budget<16;++budget) {
        int n=s.recv(b,sizeof(b));
        if(n>0) { if(input.size()+static_cast<std::size_t>(n)>max_queue) return false; input.insert(input.end(),b,b+n); }
        else return n<0 && s.last_error()==sock_error::would_block;
    }
    return true;
}
bool relay_equal(const std::vector<u8>& a,const std::vector<u8>& b) {
    if(a.size()!=b.size()) return false;
    u8 diff=0; for(std::size_t i=0;i<a.size();++i) diff=static_cast<u8>(diff|(a[i]^b[i])); return diff==0;
}
std::vector<u8> relay_mac(const std::string& key,const std::string& purpose,const std::vector<u8>& data) {
    canonical_encoder e; e.field("SteamEMRelay/1").field(purpose).field(data.data(),data.size());
    return hmac_sha256(reinterpret_cast<const u8*>(key.data()),key.size(),e.data().data(),e.data().size());
}
std::vector<u8> relay_auth(const std::string& key,const std::vector<u8>& nonce,const std::string& room,const std::string& id) {
    canonical_encoder e; e.field(nonce.data(),nonce.size()).field(room).field(id);
    return relay_mac(key,"client",e.data());
}
std::vector<u8> relay_udp(const std::vector<u8>& cookie,const std::vector<u8>& key,u64 seq,const std::vector<u8>& body) {
    byte_writer w; w.put_bytes(cookie.data(),cookie.size()); w.put_u64(seq); w.put_bytes(body.data(),body.size());
    std::vector<u8> packet=w.data();
    const std::vector<u8> mac=hmac_sha256(key.data(),key.size(),packet.data(),packet.size());
    packet.insert(packet.end(),mac.begin(),mac.end()); return packet;
}
bool relay_udp_open(const std::vector<u8>& packet,const std::vector<u8>& key,u64& seq,std::vector<u8>& body) {
    if(packet.size()<32 || packet.size()>4096) return false;
    const std::size_t n=packet.size()-32;
    const std::vector<u8> received(packet.begin()+n,packet.end());
    if(!relay_equal(received,hmac_sha256(key.data(),key.size(),packet.data(),n))) return false;
    byte_reader r(packet.data(),n); std::vector<u8> cookie;
    return r.get_bytes(cookie)&&cookie.size()==16&&r.get_u64(seq)&&r.get_bytes(body)&&r.at_end();
}

relay_client::relay_client() : udp_sequence_(0),connecting_(false),ready_(false) {}
void relay_client::configure(const relay_config& c,const std::string& room,const std::string& id) {
    stop(); config_=c; room_=room; id_=id; retry_=std::chrono::steady_clock::time_point();
}
void relay_client::stop() {
    tcp_.close(); udp_.close(); members_.clear(); input_.clear(); output_.clear(); events_.clear();
    cookie_.clear(); udp_key_.clear(); ready_=false; connecting_=false; udp_sequence_=0; udp_seen_=replay_window();
}
void relay_client::disconnect() {
    const std::set<std::string> old=members_;
    tcp_.close(); udp_.close(); members_.clear(); input_.clear(); output_.clear();
    ready_=false; connecting_=false; cookie_.clear(); udp_key_.clear();
    for(std::set<std::string>::const_iterator i=old.begin();i!=old.end();++i) events_.push_back(relay_message{left,*i,{}});
    retry_=std::chrono::steady_clock::now()+std::chrono::seconds(1);
}
bool relay_client::send(u8 type,const std::string& peer,const std::vector<u8>& data) {
    return ready_ && relay_queue(output_,relay_pack(type,peer,data));
}
bool relay_client::send_udp(const std::string& peer,const std::vector<u8>& data) {
    if(!config_.udp || !ready_ || cookie_.size()!=16 || !udp_.is_open() || data.size()>3000) return false;
    const std::vector<u8> packet=relay_udp(cookie_,udp_key_,++udp_sequence_,relay_pack(datagram,peer,data));
    return udp_.send_to(packet.data(),packet.size(),config_.address)>0;
}
std::vector<relay_message> relay_client::events() { std::vector<relay_message> out; out.swap(events_); return out; }
void relay_client::tick() {
    if(!enabled()) return;
    const auto now=std::chrono::steady_clock::now();
    if(!tcp_.is_open()) {
        if(now<retry_) return;
        if(!tcp_.open_tcp()||!tcp_.set_nonblocking(true)||!tcp_.connect(config_.address)) { disconnect(); return; }
        connecting_=true; started_=last_rx_=last_ping_=now;
    }
    if(connecting_) {
        if(now-started_>std::chrono::seconds(5)) { disconnect(); return; }
        if(!tcp_.connect(config_.address)) {
            if(tcp_.last_error()!=sock_error::would_block&&tcp_.last_error()!=sock_error::in_progress) disconnect();
            return;
        }
        if(tcp_.last_error()==sock_error::in_progress) return;
        connecting_=false;
    }
    if(!relay_flush(tcp_,output_)||!relay_read(tcp_,input_)) { disconnect(); return; }
    std::vector<u8> frame;
    for(unsigned budget=0;budget<128;++budget) {
        int status=relay_take(input_,frame); if(!status) break;
        relay_message m;
        if(status<0||!relay_unpack(frame,m)) { disconnect(); return; }
        last_rx_=now;
        if(m.type==challenge && !ready_) {
            if(m.data.size()!=64) { disconnect(); return; }
            std::vector<u8> nonce(m.data.begin(),m.data.begin()+32),proof(m.data.begin()+32,m.data.end());
            if(!relay_equal(proof,relay_mac(config_.key,"server",nonce))) { disconnect(); return; }
            byte_writer auth; auth.put_string(room_); auth.put_bytes(relay_auth(config_.key,nonce,room_,id_).data(),32);
            if(!relay_queue(output_,relay_pack(registration,id_,auth.data()))) { disconnect(); return; }
            udp_key_=relay_mac(config_.key,"udp",nonce);
        } else if(m.type==welcome && !ready_) {
            if(m.data.size()!=16||udp_key_.size()!=32) { disconnect(); return; }
            cookie_=m.data; ready_=true; udp_sequence_=0; udp_seen_=replay_window();
            if(config_.udp && (!udp_.open_udp()||!udp_.bind(endpoint(platform::ip_any,0))||!udp_.set_nonblocking(true))) { disconnect(); return; }
            last_ping_=std::chrono::steady_clock::time_point();
        } else if(ready_ && m.type==joined && m.peer!=id_) {
            if(members_.size()>=64) { disconnect(); return; }
            if(members_.insert(m.peer).second) events_.push_back(m);
        } else if(ready_ && m.type==left) { members_.erase(m.peer); events_.push_back(m); }
        else if(ready_ && (m.type==handshake||m.type==stream) && members_.count(m.peer)) events_.push_back(m);
    }
    if(now-last_rx_>std::chrono::seconds(15)) { disconnect(); return; }
    if(ready_ && now-last_ping_>std::chrono::seconds(2)) {
        last_ping_=now; send(ping,"",{});
        std::vector<u8> packet=relay_udp(cookie_,udp_key_,++udp_sequence_,relay_pack(ping,"",{}));
        if(udp_.is_open()) udp_.send_to(packet.data(),packet.size(),config_.address);
    }
    for(unsigned budget=0;ready_&&udp_.is_open()&&budget<128;++budget) {
        u8 b[4096]; endpoint from; int n=udp_.recv_from(b,sizeof(b),from);
        if(n<=0) break;
        if(from.ip!=config_.address.ip||from.port!=config_.address.port) continue;
        std::vector<u8> packet(b,b+n),body; u64 seq=0; relay_message m;
        if(relay_udp_open(packet,udp_key_,seq,body)&&udp_seen_.accept(seq)&&relay_unpack(body,m)&&
           m.type==datagram&&members_.count(m.peer)) events_.push_back(m);
    }
    if(!relay_flush(tcp_,output_)) disconnect();
}
} }
