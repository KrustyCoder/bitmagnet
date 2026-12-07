#include <libtorrent/session.hpp>
#include <libtorrent/version.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <curl/curl.h>
#include <boost/asio/ip/address_v4.hpp>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <memory>
#include "metrics.hpp"

namespace lt=libtorrent;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
volatile std::sig_atomic_t stopping=0;
void stop(int){stopping=1;}
std::string env(const char* key){
 const char* value=std::getenv(key);
 if(!value||!*value)throw std::runtime_error(std::string("missing ")+key);
 return value;
}
std::string hex(const char* p,std::size_t n){
 const char alphabet[]="0123456789abcdef";
 std::string out(n*2,'0');
 for(std::size_t i=0;i<n;++i){auto c=static_cast<unsigned char>(p[i]);out[2*i]=alphabet[c>>4];out[2*i+1]=alphabet[c&15];}
 return out;
}
bool public_v4(const lt::udp::endpoint& ep){
 if(!ep.address().is_v4()||ep.port()==0)return false;
 auto x=ep.address().to_v4().to_bytes();
 auto a=x[0],b=x[1];
 return a!=0&&a!=10&&a!=127&&a<224&&!(a==169&&b==254)&&!(a==172&&b>=16&&b<=31)&&!(a==192&&(b==168||b==0||b==2))&&!(a==100&&b>=64&&b<=127)&&!(a==198&&(b==18||b==19||b==51))&&!(a==203&&b==0);
}
CrawlerMetrics metrics;
struct Sender {
 CURL* curl=nullptr;
 curl_slist* headers=nullptr;
 explicit Sender(const std::string& url,const std::string& token){
  curl=curl_easy_init();if(!curl)throw std::runtime_error("curl init failed");
  headers=curl_slist_append(headers,"Content-Type: application/json");
  headers=curl_slist_append(headers,("Authorization: Bearer "+token).c_str());
  curl_easy_setopt(curl,CURLOPT_URL,url.c_str());
  curl_easy_setopt(curl,CURLOPT_HTTPHEADER,headers);
  curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT,5L);
  curl_easy_setopt(curl,CURLOPT_TIMEOUT,115L);
  curl_easy_setopt(curl,CURLOPT_NOSIGNAL,1L);
  curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,+[](char*,size_t a,size_t b,void*)->size_t{return a*b;});
 }
 ~Sender(){curl_slist_free_all(headers);curl_easy_cleanup(curl);}
 bool post(const std::string& body){
  curl_easy_setopt(curl,CURLOPT_POSTFIELDS,body.data());
  curl_easy_setopt(curl,CURLOPT_POSTFIELDSIZE_LARGE,static_cast<curl_off_t>(body.size()));
  long status=0;
  auto result=curl_easy_perform(curl);
  if(result==CURLE_OK)curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&status);
  if(result==CURLE_OK&&status==200)return true;
  ++metrics.ingest_failures;
  if(status>=400&&status<500&&status!=429)throw std::runtime_error("batch permanently rejected: "+std::to_string(status));
  std::cerr<<"{\"level\":\"warn\",\"event\":\"batch_retry\",\"message\":\"batch retry required\",\"status\":"<<status<<"}\n";
  return false;
 }
};
struct Active {lt::torrent_handle handle;Clock::time_point deadline;};
int main(int argc,char** argv){
 if(argc==2&&std::string(argv[1])=="--version"){
  std::cout<<"bitmagnet rewrite crawler (libtorrent "<<LIBTORRENT_VERSION<<")\n";
  return 0;
 }
 try{
  std::signal(SIGINT,stop);std::signal(SIGTERM,stop);
  if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)throw std::runtime_error("curl global init failed");
  Sender sender(env("INGEST_URL"),env("INGEST_TOKEN"));
  lt::settings_pack settings;
  settings.set_bool(lt::settings_pack::enable_dht,true);
  settings.set_bool(lt::settings_pack::enable_lsd,false);
  settings.set_bool(lt::settings_pack::enable_upnp,false);
  settings.set_bool(lt::settings_pack::enable_natpmp,false);
  settings.set_int(lt::settings_pack::connections_limit,128);
  settings.set_int(lt::settings_pack::max_metadata_size,2*1024*1024);
  settings.set_int(lt::settings_pack::alert_queue_size,2048);
  settings.set_int(lt::settings_pack::alert_mask,static_cast<int>(lt::alert_category::dht_operation|lt::alert_category::error|lt::alert_category::status));
  lt::session session(settings);
  std::deque<lt::udp::endpoint> nodes;
  std::set<lt::udp::endpoint> knownNodes;
  auto addNode=[&](const lt::udp::endpoint& ep){
   if(public_v4(ep)&&knownNodes.size()<65536&&knownNodes.insert(ep).second)nodes.push_back(ep);
  };
  std::istringstream seeds(env("DHT_SEEDS"));
  for(std::string item;std::getline(seeds,item,',');){
   auto p=item.find(':');if(p==std::string::npos)throw std::runtime_error("DHT_SEEDS requires IPv4:port");
   auto port=std::stoi(item.substr(p+1));if(port<1||port>65535)throw std::runtime_error("bad port");
   addNode(lt::udp::endpoint(boost::asio::ip::make_address_v4(item.substr(0,p)),static_cast<unsigned short>(port)));
  }
  if(nodes.empty())throw std::runtime_error("no usable public seed nodes");
  std::unique_ptr<MetricsServer> metrics_server;
  if(const char* token=std::getenv("METRICS_TOKEN");token&&*token)metrics_server=std::make_unique<MetricsServer>(metrics,token,9101);
  std::cerr<<"{\"level\":\"info\",\"event\":\"crawler_started\",\"message\":\"crawler started\"}\n";
  std::map<lt::sha1_hash,Active> active;
  std::map<lt::sha1_hash,Clock::time_point> seen;
  std::deque<lt::sha1_hash> candidates;
  std::vector<std::string> batch;
  std::size_t batchBytes=0;
  auto lastFlush=Clock::now(),nextProbe=Clock::now(),nextPrune=Clock::now();
  auto& discovered=metrics.observations;auto& stored=metrics.acknowledged;auto& dropped=metrics.dropped;auto& failed=metrics.metadata_failures;
  std::random_device rng;
  auto flush=[&](){
   if(batch.empty())return;
   std::string body="{\"version\":1,\"records\":[";
   for(std::size_t i=0;i<batch.size();++i){if(i)body+=',';body+=batch[i];}
   body+="]}";
   while(!sender.post(body)){
    if(stopping)throw std::runtime_error("shutdown with unacknowledged batch");
    std::this_thread::sleep_for(5s);
   }
   stored+=batch.size();++metrics.batches;metrics.batch_bytes+=body.size();batch.clear();batchBytes=0;metrics.pending=0;lastFlush=Clock::now();
   std::cerr<<"{\"level\":\"info\",\"event\":\"batch_acknowledged\",\"message\":\"batch acknowledged\",\"observations\":"<<discovered.load()<<",\"acknowledged\":"<<stored.load()<<",\"dropped\":"<<dropped.load()<<",\"metadata_failures\":"<<failed.load()<<"}\n";
  };
  while(!stopping){
   auto now=Clock::now();
   std::vector<lt::alert*> alerts;session.pop_alerts(&alerts);
   for(auto* a:alerts){
    if(auto* sample=lt::alert_cast<lt::dht_sample_infohashes_alert>(a)){
     for(const auto& n:sample->nodes())addNode(n.second);
     for(const auto& hash:sample->samples()){
      ++discovered;
      if(seen.count(hash)){++metrics.duplicates;continue;}
      if(candidates.size()>=1024||seen.size()>=65536){++dropped;continue;}
      seen.emplace(hash,now+30min);candidates.push_back(hash);
     }
    }
   }
   if(now>=nextPrune){
    for(auto it=seen.begin();it!=seen.end();){if(it->second<=now&&active.count(it->first)==0)it=seen.erase(it);else ++it;}
    nextPrune=now+1min;
   }
   // One BEP51 request per second, at most one per endpoint per process.
   // Explicit seeds and discovered compact nodes only; no refresh storm.
   if(now>=nextProbe&&!nodes.empty()&&candidates.size()<512){
    lt::sha1_hash target;
    for(int i=0;i<20;++i)target.data()[i]=static_cast<char>(rng()&255);
    session.dht_sample_infohashes(nodes.front(),target);++metrics.probes;
    nodes.pop_front();nextProbe=now+1s;
   }
   while(active.size()<32&&!candidates.empty()){
    auto hash=candidates.front();candidates.pop_front();
    if(active.count(hash))continue;
    lt::add_torrent_params p;
    p.info_hashes=lt::info_hash_t(hash);
    p.save_path="/tmp";
    // Metadata only: do not request payload pieces.
    p.flags|=lt::torrent_flags::upload_mode|lt::torrent_flags::stop_when_ready;
    p.flags&=~lt::torrent_flags::auto_managed;
    p.flags&=~lt::torrent_flags::paused;
    lt::error_code ec;
    ++metrics.metadata_attempts;auto handle=session.add_torrent(std::move(p),ec);
    if(ec){++failed;continue;}
    active.emplace(hash,Active{handle,now+120s});
   }
   for(auto it=active.begin();it!=active.end();){
    auto ti=it->second.handle.torrent_file();
    if(ti&&ti->is_valid()&&!ti->info_section().empty()){
     auto info=ti->info_section();
     auto name=ti->name();
     if(info.size()>2*1024*1024||name.empty()||name.size()>4096||ti->total_size()<0){++failed;}
     else {
      auto record="{\"infohash\":\""+hex(it->first.data(),20)+"\",\"raw_hex\":\""+hex(info.data(),info.size())+"\",\"name_hex\":\""+hex(name.data(),name.size())+"\",\"size_bytes\":"+std::to_string(ti->total_size())+"}";
      if(batch.size()>=32||batchBytes+record.size()>8*1024*1024)flush();
      ++metrics.metadata_success;metrics.raw_bytes+=info.size();batchBytes+=record.size()+1;batch.push_back(std::move(record));metrics.pending=batch.size();
     }
     session.remove_torrent(it->second.handle);
     it=active.erase(it);
    }else if(now>=it->second.deadline){
     ++failed;session.remove_torrent(it->second.handle);it=active.erase(it);
    }else ++it;
   }
   metrics.active=active.size();metrics.candidates=candidates.size();metrics.frontier=nodes.size();
   if(!batch.empty()&&(batch.size()>=32||now-lastFlush>=2s))flush();
   std::this_thread::sleep_for(100ms);
  }
  flush();
  if(!active.empty()||!candidates.empty())std::cerr<<"{\"level\":\"warn\",\"event\":\"shutdown_discarded\",\"message\":\"unacknowledged discovery candidates discarded\",\"count\":"<<active.size()+candidates.size()<<"}\n";
  return 0;
 }catch(const std::exception& e){(void)e;std::cerr<<"{\"level\":\"error\",\"event\":\"crawler_stopped\",\"message\":\"crawler stopped\"}\n";return 1;}
}
