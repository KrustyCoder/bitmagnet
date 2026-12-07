#pragma once
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>
#include <sys/resource.h>

// Scraping runs independently of the DHT and potentially blocked batch retries.
struct CrawlerMetrics {
 std::atomic<uint64_t> observations{0},duplicates{0},dropped{0},probes{0},metadata_attempts{0},metadata_success{0},metadata_failures{0},acknowledged{0},batches{0},ingest_failures{0},raw_bytes{0},batch_bytes{0};
 std::atomic<uint64_t> active{0},candidates{0},frontier{0},pending{0};
 std::string render() const {
  std::string out;
  auto emit=[&](const char* name,const std::atomic<uint64_t>& value){out+="bitmagnet_crawler_"+std::string(name)+" "+std::to_string(value.load())+"\n";};
  emit("observations_total",observations);emit("duplicates_total",duplicates);emit("queue_drops_total",dropped);emit("dht_probes_total",probes);
  emit("metadata_attempts_total",metadata_attempts);emit("metadata_success_total",metadata_success);emit("metadata_failures_total",metadata_failures);
  emit("acknowledged_metadata_total",acknowledged);emit("acknowledged_batches_total",batches);emit("ingest_failures_total",ingest_failures);
  emit("raw_metadata_bytes_total",raw_bytes);emit("acknowledged_batch_bytes_total",batch_bytes);
  emit("active_metadata",active);emit("candidate_queue",candidates);emit("node_frontier",frontier);emit("pending_batch_records",pending);
  struct rusage u{};if(getrusage(RUSAGE_SELF,&u)==0){out+="process_cpu_seconds_total "+std::to_string(u.ru_utime.tv_sec+u.ru_utime.tv_usec/1e6+u.ru_stime.tv_sec+u.ru_stime.tv_usec/1e6)+"\n";out+="process_max_resident_memory_bytes "+std::to_string(static_cast<uint64_t>(u.ru_maxrss)*1024)+"\n";}
  return out;
 }
};
class MetricsServer {
 using tcp=boost::asio::ip::tcp;
 boost::asio::io_context ctx;
 tcp::acceptor listener;
 const CrawlerMetrics& metrics;
 std::string auth;
 std::atomic<bool> stop{false};
 std::thread worker;
 void run(){
  namespace beast=boost::beast;namespace http=beast::http;
  while(!stop){
   beast::tcp_stream stream(ctx);beast::error_code ec;
   listener.accept(stream.socket(),ec);
   if(ec){std::this_thread::sleep_for(std::chrono::milliseconds(100));continue;}
   try{
    beast::flat_buffer buffer;http::request_parser<http::empty_body> parser;parser.header_limit(8192);parser.body_limit(0);
    ctx.restart();stream.expires_after(std::chrono::seconds(2));http::async_read(stream,buffer,parser,[&](beast::error_code e,size_t){ec=e;});ctx.run();
    if(ec)continue;
    auto req=parser.release();http::response<http::string_body> res{http::status::ok,req.version()};
    if(req.method()!=http::verb::get||req.target()!="/metrics"){res.result(http::status::not_found);res.body()="not found\n";}
    else if(req[http::field::authorization]!=auth){res.result(http::status::unauthorized);res.body()="unauthorized\n";}
    else res.body()=metrics.render();
    res.set(http::field::content_type,"text/plain; version=0.0.4");res.keep_alive(false);res.prepare_payload();
    ctx.restart();stream.expires_after(std::chrono::seconds(2));http::async_write(stream,res,[](beast::error_code,size_t){});ctx.run();
   }catch(const std::exception&){/* next scrape can retry; no request details logged */}
  }
 }
public:
 MetricsServer(const CrawlerMetrics& m,const std::string& token,unsigned short port):listener(ctx,tcp::endpoint(tcp::v4(),port)),metrics(m),auth("Bearer "+token){
  if(token.size()<32)throw std::runtime_error("metrics token requires 32 characters");
  listener.non_blocking(true);worker=std::thread([this]{run();});
 }
 ~MetricsServer(){stop=true;if(worker.joinable())worker.join();}
 MetricsServer(const MetricsServer&)=delete;MetricsServer& operator=(const MetricsServer&)=delete;
};
