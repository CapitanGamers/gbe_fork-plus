#include "doctest.h"
#include "net/steamem_relay.h"

using namespace eosr;
using namespace eosr::steamem;

TEST_CASE("SteamEM endpoints are numeric IPv4 with bounded nonzero ports") {
    platform::endpoint ep;
    REQUIRE(parse_endpoint("10.18.2.3:55800",ep));
    CHECK(ep.ip==0x0a120203U);
    CHECK(ep.port==55800);
    REQUIRE(parse_endpoint("127.0.0.1",ep));
    CHECK(ep.port==55789);
    const char* invalid[]={"epicgames.com:443","::1:55800","1.2.3:5","256.1.2.3:5",
                           "1.2.3.4:0","1.2.3.4:65536","1.2.3.4:","1.2.3.4:5x",
                           "224.0.0.1:5","0.0.0.0:5","1.2.3.4:99999999999"};
    for(const auto* value:invalid) CHECK_FALSE(parse_endpoint(value,ep));
}

TEST_CASE("SteamEM relay framing rejects malicious sizes and preserves partial frames") {
    const std::vector<u8> data(113,42);
    std::vector<u8> input,body;
    REQUIRE(relay_queue(input,relay_pack(stream,"peer",data)));
    const auto whole=input;
    input.resize(whole.size()-1);
    CHECK(relay_take(input,body)==0);
    input=whole;
    REQUIRE(relay_take(input,body)==1);
    relay_message message;
    REQUIRE(relay_unpack(body,message));
    CHECK(message.type==stream);
    CHECK(message.peer=="peer");
    CHECK(message.data==data);
    CHECK(input.empty());
    input={0,0,0,0};CHECK(relay_take(input,body)==-1);
    input={0xff,0xff,0xff,0xff};CHECK(relay_take(input,body)==-1);
    CHECK_FALSE(relay_queue(input,std::vector<u8>(256*1024+1,0)));
    body.push_back(0);
    CHECK_FALSE(relay_unpack(body,message));
}

TEST_CASE("SteamEM relay registration binds nonce room and identity to the key") {
    const std::string key(64,'a');
    const std::vector<u8> nonce(32,1);
    const auto proof=relay_auth(key,nonce,"room","alice");
    CHECK_FALSE(relay_equal(proof,relay_auth(std::string(64,'b'),nonce,"room","alice")));
    CHECK_FALSE(relay_equal(proof,relay_auth(key,std::vector<u8>(32,2),"room","alice")));
    CHECK_FALSE(relay_equal(proof,relay_auth(key,nonce,"another-room","alice")));
    CHECK_FALSE(relay_equal(proof,relay_auth(key,nonce,"room","bob")));
    CHECK_FALSE(relay_equal(relay_mac(key,"server",nonce),relay_mac(key,"udp",nonce)));
}

TEST_CASE("SteamEM relay UDP rejects tampering wrong keys and replays") {
    const std::vector<u8> key(32,3),cookie(16,4),body(100,5);
    const auto packet=relay_udp(cookie,key,10,body);
    std::vector<u8> decoded;u64 seq=0;
    REQUIRE(relay_udp_open(packet,key,seq,decoded));
    CHECK(seq==10);
    CHECK(decoded==body);
    replay_window seen;
    CHECK(seen.accept(seq));
    CHECK_FALSE(seen.accept(seq));
    CHECK_FALSE(relay_udp_open(packet,std::vector<u8>(32,6),seq,decoded));
    auto corrupt=packet;corrupt[corrupt.size()/2]^=1;
    CHECK_FALSE(relay_udp_open(corrupt,key,seq,decoded));
    corrupt=packet;corrupt.back()^=1;
    CHECK_FALSE(relay_udp_open(corrupt,key,seq,decoded));
    CHECK_FALSE(relay_udp_open(std::vector<u8>(31,0),key,seq,decoded));
}
