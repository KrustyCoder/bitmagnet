#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <boost/json/src.hpp>
#include <curl/curl.h>
#include <openssl/crypto.h>
#include <openssl/sha.h>
#include <zstd.h>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <csignal>
#include <sys/resource.h>
#include <iomanip>
#include "metadata.hpp"
#include "adaptive_dictionary.hpp"
#include "crossfiles.hpp"
#include "webui.hpp"
#include "webui_extra.hpp"
#include <openssl/rand.h>
#include <optional>
#include <openssl/evp.h>
#include <charconv>

namespace net=boost::asio;
namespace beast=boost::beast;
namespace http=beast::http;
namespace j=boost::json;
using tcp=net::ip::tcp;
using Clock=std::chrono::steady_clock;
using Deadline=Clock::time_point;
using namespace std::chrono_literals;
constexpr size_t max_body=16<<20, max_raw=2<<20, max_response=8<<20;
using Headers=std::map<std::string,std::string>;
struct Bad:std::runtime_error{using runtime_error::runtime_error;};
struct Conflict:std::runtime_error{using runtime_error::runtime_error;};
std::string required(const char* key){const char* v=std::getenv(key);if(!v||!*v)throw std::runtime_error(std::string("missing ")+key);return v;}
std::string setting(const char* key,const char* fallback){const char* v=std::getenv(key);return v? v:fallback;}
std::string lower(std::string s){for(auto& c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return s;}
std::string trim(std::string s){auto a=s.find_first_not_of(" \t\r\n");return a==std::string::npos?"":s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
std::string hex(const unsigned char* p,size_t n){std::string s(n*2,'0');const char* a="0123456789abcdef";for(size_t i=0;i<n;++i){s[2*i]=a[p[i]>>4];s[2*i+1]=a[p[i]&15];}return s;}
std::string sha1(const std::string& s){unsigned char d[SHA_DIGEST_LENGTH];SHA1(reinterpret_cast<const unsigned char*>(s.data()),s.size(),d);return hex(d,sizeof d);}
std::string sha256(const std::string& s){unsigned char d[SHA256_DIGEST_LENGTH];SHA256(reinterpret_cast<const unsigned char*>(s.data()),s.size(),d);return hex(d,sizeof d);}
int digit(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
bool key_ok(const std::string& s,size_t n){if(s.size()!=n*2)return false;for(char c:s)if(digit(c)<0||(c>='A'&&c<='F'))return false;return true;}
std::string unhex(const std::string& s,size_t limit){if(s.empty()||s.size()%2||s.size()/2>limit)throw Bad("invalid hex length");std::string out(s.size()/2,'\0');for(size_t i=0;i<out.size();++i){int a=digit(s[2*i]),b=digit(s[2*i+1]);if(a<0||b<0)throw Bad("invalid hex");out[i]=static_cast<char>(a*16+b);}return out;}
// Replace malformed UTF-8 before JSON serialization; retain valid bytes exactly.
std::string utf8(const std::string& s){std::string out;for(size_t i=0;i<s.size();){auto c=static_cast<unsigned char>(s[i]);size_t n=c<128?1:c>=194&&c<=223?2:c>=224&&c<=239?3:c>=240&&c<=244?4:0;bool ok=n&&i+n<=s.size();for(size_t k=1;ok&&k<n;++k){auto d=static_cast<unsigned char>(s[i+k]);ok=d>=128&&d<=191;if(k==1&&((c==224&&d<160)||(c==237&&d>=160)||(c==240&&d<144)||(c==244&&d>=144)))ok=false;}if(ok){out.append(s,i,n);i+=n;}else{out+="\xef\xbf\xbd";++i;}}return out;}
std::string text(const j::value& v){if(!v.is_string())throw Bad("expected string");return std::string(v.as_string());}
uint64_t number(const j::value& v){if(v.is_uint64())return v.as_uint64();if(v.is_int64()&&v.as_int64()>=0)return static_cast<uint64_t>(v.as_int64());throw Bad("expected nonnegative integer");}
struct Record{std::string id,digest,name,key,raw;uint64_t size; metadata::Encoded title; metadata::Layout paths; j::object row()const{return {{"infohash",id},{"raw_sha256",digest},{"name",name},{"size_bytes",size},{"object_key",key},{"raw_size",raw.size()}};}};
std::vector<Record> parse_batch(const std::string& body){
 if(body.size()>max_body)throw Bad("body limit");
 try{
  auto root=j::parse(body).as_object();if(root.size()!=2||number(root.at("version"))!=1)throw Bad("unsupported schema");
  auto& items=root.at("records").as_array();if(items.empty()||items.size()>128)throw Bad("batch size");
  std::map<std::string,size_t> seen;std::vector<Record> out;
  for(const auto& item:items){const auto& o=item.as_object();if(o.size()!=4)throw Bad("record fields");Record r;
   r.id=text(o.at("infohash"));r.raw=unhex(text(o.at("raw_hex")),max_raw);r.name=utf8(unhex(text(o.at("name_hex")),4096));r.size=number(o.at("size_bytes"));
   if(!key_ok(r.id,20)||r.raw.size()<2||r.raw.front()!='d'||r.raw.back()!='e'||sha1(r.raw)!=r.id)throw Bad("invalid infohash or framing");
   r.digest=sha256(r.raw);r.key="metadata/raw-v1/"+r.digest.substr(0,2)+"/"+r.digest.substr(2,2)+"/"+r.digest+".bencode.zst";
   r.title=metadata::encode(r.name);r.paths=metadata::extract(r.raw);
   auto [it,inserted]=seen.emplace(r.id,out.size());if(!inserted){if(out[it->second].row()!=r.row()||out[it->second].raw!=r.raw)throw Bad("conflicting batch duplicate");continue;}out.push_back(std::move(r));
  }return out;
 }catch(const Bad&){throw;}catch(const std::exception&){throw Bad("invalid batch JSON");}
}
std::string encode(const std::string& s){std::string out;const char* a="0123456789ABCDEF";for(unsigned char c:s){if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')out+=static_cast<char>(c);else{out+='%';out+=a[c>>4];out+=a[c&15];}}return out;}
std::string decode(const std::string& s){std::string out;for(size_t i=0;i<s.size();++i){if(s[i]=='+')out+=' ';else if(s[i]=='%'){if(i+2>=s.size()||digit(s[i+1])<0||digit(s[i+2])<0)throw Bad("bad query encoding");out+=static_cast<char>(digit(s[i+1])*16+digit(s[i+2]));i+=2;}else out+=s[i];}return out;}
Headers query_params(std::string s){Headers out;std::istringstream in(s);for(std::string p;std::getline(in,p,'&');){auto k=p.find('=');if(k==std::string::npos)throw Bad("invalid parameter");if(!out.emplace(decode(p.substr(0,k)),decode(p.substr(k+1))).second)throw Bad("duplicate parameter");}return out;}
struct Reply{long status=0;std::string body;Headers headers;};
struct CurlHandle{CURL* p=curl_easy_init();CurlHandle(){if(!p)throw std::runtime_error("curl init");}~CurlHandle(){curl_easy_cleanup(p);}};
struct CurlHeaders{curl_slist* p=nullptr;~CurlHeaders(){curl_slist_free_all(p);}void add(const std::string& s){auto* next=curl_slist_append(p,s.c_str());if(!next)throw std::bad_alloc();p=next;}};
size_t body_cb(char* p,size_t a,size_t b,void* arg) noexcept {try{auto& s=static_cast<Reply*>(arg)->body;size_t n=a*b;if(n>max_response-s.size())return 0;s.append(p,n);return n;}catch(...){return 0;}}
size_t header_cb(char* p,size_t a,size_t b,void* arg) noexcept {try{size_t n=a*b;auto& h=static_cast<Reply*>(arg)->headers;std::string s(p,n);if(s.rfind("HTTP/",0)==0)h.clear();auto i=s.find(':');if(i!=std::string::npos){if(h.size()>=128)return 0;h[lower(s.substr(0,i))]=trim(s.substr(i+1));}return n;}catch(...){return 0;}}
Reply request(const std::string& method,const std::string& url,const std::string& body,const std::string& user,const std::string& pass,const Headers& headers,Deadline deadline,const std::string& sig={}){
 auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count();if(ms<=0)throw std::runtime_error("dependency deadline");
 thread_local CurlHandle h;auto* c=h.p;curl_easy_reset(c);Reply r;CurlHeaders list;for(const auto& [k,v]:headers)list.add(k+": "+v);list.add("Expect:");
 curl_easy_setopt(c,CURLOPT_URL,url.c_str());curl_easy_setopt(c,CURLOPT_PROTOCOLS_STR,"http,https");curl_easy_setopt(c,CURLOPT_PROXY,"");curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT_MS,5000L);curl_easy_setopt(c,CURLOPT_TIMEOUT_MS,static_cast<long>(std::min<int64_t>(ms,45000)));
 if(!user.empty()||!pass.empty()){curl_easy_setopt(c,CURLOPT_USERNAME,user.c_str());curl_easy_setopt(c,CURLOPT_PASSWORD,pass.c_str());curl_easy_setopt(c,CURLOPT_HTTPAUTH,sig.empty()?CURLAUTH_BASIC:CURLAUTH_AWS_SIGV4);}if(!sig.empty())curl_easy_setopt(c,CURLOPT_AWS_SIGV4,sig.c_str());
 curl_easy_setopt(c,CURLOPT_HTTPHEADER,list.p);curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,body_cb);curl_easy_setopt(c,CURLOPT_WRITEDATA,&r);curl_easy_setopt(c,CURLOPT_HEADERFUNCTION,header_cb);curl_easy_setopt(c,CURLOPT_HEADERDATA,&r);
 if(method=="HEAD")curl_easy_setopt(c,CURLOPT_NOBODY,1L);else{curl_easy_setopt(c,CURLOPT_CUSTOMREQUEST,method.c_str());curl_easy_setopt(c,CURLOPT_POSTFIELDS,body.data());curl_easy_setopt(c,CURLOPT_POSTFIELDSIZE_LARGE,static_cast<curl_off_t>(body.size()));}
 auto err=curl_easy_perform(c);if(err!=CURLE_OK)throw std::runtime_error("dependency transport error");curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&r.status);return r;
}
struct Objects{virtual ~Objects()=default;virtual void put(const Record&,Deadline)=0;virtual void ping(Deadline)=0;};
struct SearchOptions {uint64_t min_bytes=0,max_bytes=UINT64_MAX;std::string files;bool descending=false;};
struct Index{virtual ~Index()=default;
 virtual std::string filtered(const std::string& q,const std::string& after,unsigned limit,const SearchOptions& f,Deadline d){if(f.min_bytes||f.max_bytes!=UINT64_MAX||!f.files.empty()||f.descending)throw Bad("filters unavailable");return search(q,after,limit,d);}
 virtual std::string details(const std::string&,uint64_t,Deadline){throw std::runtime_error("details unavailable");}
 virtual std::string media(const std::string&,Deadline){return "";}
 virtual void link(const std::string&,const webui::Media&,Deadline){throw std::runtime_error("media table unavailable");}
 virtual bool media_ready(Deadline){return false;}
 virtual std::string stats(Deadline){return "";}
 virtual void index_files(const std::vector<Record>&,Deadline){}
 virtual std::string file_matches(const std::string&,uint32_t,Deadline){return "";}
 virtual std::string dictionary_status(){return "Fixed dictionary";}
virtual Headers existing(const std::vector<Record>&,Deadline)=0;virtual void insert(const std::vector<Record>&,Deadline)=0;virtual std::string search(const std::string&,const std::string&,unsigned,Deadline)=0;virtual void ping(Deadline)=0;};
struct S3:Objects{
 std::string base,user,pass,bucket,sig;
 S3():base((setting("S3_TLS","true")=="false"?"http://":"https://")+required("S3_ENDPOINT")),user(required("S3_ACCESS_KEY")),pass(required("S3_SECRET_KEY")),bucket(required("S3_BUCKET")),sig("aws:amz:"+setting("S3_REGION","us-east-1")+":s3"){if(bucket.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-")!=std::string::npos)throw std::runtime_error("invalid bucket");base+="/"+bucket;}
 Reply call(const std::string& method,const std::string& path,const std::string& body,Headers h,Deadline d){h["x-amz-content-sha256"]=sha256(body);return request(method,base+path,body,user,pass,h,d,sig);}
 void ping(Deadline d)override{if(call("HEAD","","",{},d).status!=200)throw std::runtime_error("bucket not ready");}
 void init(){auto d=Clock::now()+30s;auto r=call("HEAD","","",{},d);if(r.status==200)return;if(r.status==404&&setting("S3_CREATE_BUCKET","false")=="true"){auto w=call("PUT","","",{},d);if(w.status>=200&&w.status<300)return;if(w.status==409){ping(d);return;}}throw std::runtime_error("bucket unavailable");}
 void put(const Record& r,Deadline d)override{auto path="/"+r.key;auto found=call("HEAD",path,"",{},d);if(found.status==200){if(found.headers["x-amz-meta-raw-sha256"]!=r.digest||found.headers["x-amz-meta-raw-size"]!=std::to_string(r.raw.size()))throw std::runtime_error("object metadata mismatch");return;}if(found.status!=404)throw std::runtime_error("object lookup failed");std::string z(ZSTD_compressBound(r.raw.size()),'\0');auto n=ZSTD_compress(z.data(),z.size(),r.raw.data(),r.raw.size(),3);if(ZSTD_isError(n))throw std::runtime_error("compression failed");z.resize(n);auto w=call("PUT",path,z,{{"Content-Type","application/zstd"},{"x-amz-meta-raw-sha256",r.digest},{"x-amz-meta-raw-size",std::to_string(r.raw.size())}},d);if(w.status<200||w.status>=300)throw std::runtime_error("object write failed");}
};
struct ClickHouse:Index{
 std::string base=required("CLICKHOUSE_URL"),user=required("CLICKHOUSE_USER"),pass=required("CLICKHOUSE_PASSWORD");
 std::string schema=setting("INDEX_SCHEMA","v2");
 bool file_index=setting("FILE_MATCH_INDEX","false")=="true";
 adaptive::Dictionary dictionary;adaptive::Trainer trainer;
 std::mutex dictionary_mutex;
 bool v3()const{return schema=="v3";}
 bool v2()const{return schema=="v2"||v3();}
 std::string table()const{return v3()?"torrents_v3":v2()?"torrents_v2":"torrents";}
 std::string source()const{return v3()?"torrents_v3_read AS t":v2()?"torrents_v2 AS t FINAL":"torrents AS t FINAL";}
 std::string dictionary_status()override{std::lock_guard<std::mutex> lock(dictionary_mutex);return v3()?"Adaptive dictionary: "+std::to_string(dictionary.words.size())+" tokens, version "+dictionary.hash.substr(0,12):"Fixed dictionary (v1/v2)";}
 void persist_dictionary(const adaptive::Dictionary& dict,Deadline d){
  std::string body=unhex(dict.hash,32);metadata::varint(body,dict.words.size());for(const auto& word:dict.words)metadata::str(body,word);
  if(!trim(call("INSERT INTO dictionary_versions (dictionary_id,tokens) FORMAT RowBinary",{},body,d)).empty())throw std::runtime_error("dictionary insert failed");
 }
 void init_dictionary(Deadline d){
  auto data=trim(call("SELECT lower(hex(dictionary_id)) AS id,arrayMap(x->hex(x),tokens) AS tokens FROM dictionary_versions FINAL ORDER BY created_at DESC,dictionary_id DESC LIMIT 1 FORMAT JSONEachRow",{},"",d));
  if(data.empty()){
   if(trim(call("SELECT count() FROM (SELECT 1 FROM torrents_v3 LIMIT 1)",{},"",d))!="0")throw std::runtime_error("missing dictionary for existing data");
   persist_dictionary(dictionary,d);
  }else{
   auto o=j::parse(data).as_object();std::vector<std::string> words;
   for(const auto& item:o.at("tokens").as_array())words.push_back(unhex(text(item),64));
   adaptive::Dictionary saved(std::move(words));if(saved.hash!=text(o.at("id")))throw std::runtime_error("dictionary checksum mismatch");dictionary=std::move(saved);
  }
  // Missing dictionary IDs must not cause an INNER JOIN to hide existing records.
  if(trim(call("SELECT count() FROM (SELECT dictionary_id FROM torrents_v3 WHERE dictionary_id NOT IN (SELECT dictionary_id FROM dictionary_versions) LIMIT 1)",{},"",d))!="0")throw std::runtime_error("unresolved dictionary reference");
 }
 void init(){
  if(schema!="v1"&&schema!="v2"&&schema!="v3")throw std::runtime_error("invalid INDEX_SCHEMA");
  auto d=Clock::now()+30s;
  for(const auto& old:std::vector<std::string>{"torrents","torrents_v2","torrents_v3"}){
   if(old==table())continue;auto exists=trim(call("EXISTS TABLE "+old,{},"",d));
   if(exists!="0"&&exists!="1")throw std::runtime_error("schema check failed");
   if(exists=="1"&&trim(call("SELECT count() FROM (SELECT 1 FROM "+old+" LIMIT 1)",{},"",d))!="0")throw std::runtime_error("another index contains data; migrate before switching");
  }
  if(v3())init_dictionary(d);
  if(file_index&&trim(call("EXISTS TABLE file_match_keys",{},"",d))!="1")throw std::runtime_error("file index schema missing");
  ping(d);
 }
 std::string call(const std::string& sql,Headers p,const std::string& body,Deadline d){p["database"]="bitmagnet_rewrite";p["query"]=sql;p["wait_end_of_query"]="1";std::string url=base+(base.find('?')==std::string::npos?"?":"&");for(const auto& [k,v]:p)url+=encode(k)+"="+encode(v)+"&";auto r=request("POST",url,body,user,pass,{{"Content-Type","text/plain"}},d);if(r.status!=200||r.headers.count("x-clickhouse-exception-code"))throw std::runtime_error("ClickHouse query failed");return r.body;}
 void ping(Deadline d)override{call("SELECT 1 FROM "+table()+" LIMIT 0",{},"",d);}
 Headers existing(const std::vector<Record>& rs,Deadline d)override{std::string keys;for(const auto& r:rs){if(!key_ok(r.id,20))throw Bad("invalid key");if(!keys.empty())keys+=',';keys+=v2()?"unhex('"+r.id+"')":"'"+r.id+"'";}auto data=call((v2()?"SELECT lower(hex(t.infohash)) AS infohash, lower(hex(t.raw_sha256)) AS raw_sha256 FROM "+table()+" AS t FINAL WHERE t.infohash IN (":"SELECT infohash, raw_sha256 FROM torrents FINAL WHERE infohash IN (")+keys+") FORMAT JSONEachRow",{},"",d);Headers result;std::istringstream in(data);for(std::string line;std::getline(in,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();auto id=text(o.at("infohash")),hash=text(o.at("raw_sha256"));if(!key_ok(id,20)||!key_ok(hash,32))throw std::runtime_error("invalid index result");auto [it,ok]=result.emplace(id,hash);if(!ok&&it->second!=hash)throw std::runtime_error("conflicting index rows");}return result;}
 void insert(const std::vector<Record>& rs,Deadline d)override{
  std::string body;
  std::unique_lock<std::mutex> lock(dictionary_mutex);
  if(v3()&&trainer.ready(1024)){
   auto next=trainer.train();if(next.hash!=dictionary.hash){persist_dictionary(next,d);dictionary=std::move(next);}trainer.reset();
  }
  if(v2()){
   for(const auto& r:rs){
    body+=unhex(r.id,20);body+=unhex(r.digest,32);metadata::fixed(body,r.size,8);metadata::fixed(body,r.raw.size(),4);
    if(v3()){
     body+=unhex(dictionary.hash,32);auto title=dictionary.encode(r.name);auto paths=dictionary.encode_layout(r.paths);
     metadata::ids(body,title);metadata::literals(body,title);metadata::layout(body,paths);
    }else{metadata::fixed(body,metadata::version,1);metadata::ids(body,r.title);metadata::literals(body,r.title);metadata::layout(body,r.paths);}
   }
  }else for(const auto& r:rs)body+=j::serialize(r.row())+"\n";
  auto sql=v2()?"INSERT INTO "+table()+" (infohash,raw_sha256,size_bytes,raw_size,"+std::string(v3()?"dictionary_id":"encoding_version")+",name_ids,name_literals,path_parent,path_ids,path_literals,file_node,file_size) FORMAT RowBinary":"INSERT INTO torrents FORMAT JSONEachRow";
  if(!trim(call(sql,{},body,d)).empty())throw std::runtime_error("unexpected insert response");
  if(v3())for(const auto& r:rs)trainer.add(r.name,r.paths);
 }
 std::string search(const std::string& q,const std::string& after,unsigned limit,Deadline d)override{return call(v2()?"SELECT lower(hex(t.infohash)) AS infohash, t.name AS name, t.size_bytes AS size_bytes, lower(hex(t.raw_sha256)) AS raw_sha256 FROM "+source()+" WHERE (empty({after:String}) OR t.infohash > unhex({after:String})) AND (empty({q:String}) OR positionCaseInsensitiveUTF8(t.name,{q:String}) > 0) ORDER BY t.infohash LIMIT {limit:UInt32} FORMAT JSONEachRow":"SELECT infohash, name, size_bytes, raw_sha256 FROM torrents FINAL WHERE infohash > {after:String} AND (empty({q:String}) OR positionCaseInsensitiveUTF8(name,{q:String}) > 0) ORDER BY infohash LIMIT {limit:UInt32} FORMAT JSONEachRow",{{"param_q",q},{"param_after",after},{"param_limit",std::to_string(limit)}},"",d);}
 std::string filtered(const std::string& q,const std::string& after,unsigned limit,const SearchOptions& f,Deadline d)override{
  if(!v2()&&!f.files.empty())throw Bad("file count filter requires v2");
  if(f.min_bytes==0&&f.max_bytes==UINT64_MAX&&f.files.empty()&&!f.descending)return search(q,after,limit,d);
  std::string hash=v2()?"t.infohash":"t.infohash", cursor=v2()?"unhex({after:String})":"{after:String}";
  std::string sql=v2()?"SELECT lower(hex(t.infohash)) AS infohash,t.name AS name,t.size_bytes AS size_bytes,lower(hex(t.raw_sha256)) AS raw_sha256 FROM "+source()+" WHERE ":"SELECT t.infohash AS infohash,t.name AS name,t.size_bytes AS size_bytes,t.raw_sha256 AS raw_sha256 FROM torrents AS t FINAL WHERE ";
  sql+="(empty({after:String}) OR "+hash+(f.descending?" < ":" > ")+cursor+") AND (empty({q:String}) OR positionCaseInsensitiveUTF8(t.name,{q:String}) > 0) AND t.size_bytes >= {min:UInt64} AND t.size_bytes <= {max:UInt64}";
  if(f.files=="single")sql+=" AND length(t.file_node) = 1";else if(f.files=="multi")sql+=" AND length(t.file_node) > 1";
  sql+=" ORDER BY t.infohash "+std::string(f.descending?"DESC":"ASC")+" LIMIT {limit:UInt32} FORMAT JSONEachRow";
  return call(sql,{{"param_q",q},{"param_after",after},{"param_min",std::to_string(f.min_bytes)},{"param_max",std::to_string(f.max_bytes)},{"param_limit",std::to_string(limit)}},"",d);
 }
 std::string details(const std::string& hash,uint64_t offset,Deadline d)override{
  // Read only a single immutable layout. Parent array and hex components preserve arbitrary original bytes.
  auto sql=v2()?"SELECT lower(hex(t.infohash)) AS infohash,t.name AS name,t.size_bytes AS size_bytes,length(t.file_node) AS total,t.path_parent AS parents,arrayMap((ids,lits)->hex("+std::string(v3()?"rewrite_decode_adaptive(ids,lits,t.dictionary_tokens)":"rewrite_decode_v1(ids,lits)")+"),t.path_ids,t.path_literals) AS components,arraySlice(t.file_node,{offset:UInt64}+1,50) AS nodes,arraySlice(t.file_size,{offset:UInt64}+1,50) AS sizes FROM "+source()+" WHERE t.infohash = unhex({hash:String}) LIMIT 1 FORMAT JSONEachRow":"SELECT infohash,name,size_bytes FROM torrents FINAL WHERE infohash = {hash:String} LIMIT 1 FORMAT JSONEachRow";
  Headers params{{"param_hash",hash}};if(v2())params["param_offset"]=std::to_string(offset);
  return call(sql,params,"",d);
 }
 bool media_ready(Deadline d)override{return trim(call("EXISTS TABLE media_links",{},"",d))=="1";}
 std::string media(const std::string& hash,Deadline d)override{
  if(!media_ready(d))return "";
  return call("SELECT kind,tmdb_id,title,release_date,overview,poster FROM media_links FINAL WHERE infohash=unhex({hash:String}) LIMIT 1 FORMAT JSONEachRow",{{"param_hash",hash}},"",d);
 }
 void link(const std::string& hash,const webui::Media& media,Deadline d)override{
  if(!key_ok(hash,20)||!media.id||(media.kind!="movie"&&media.kind!="tv"))throw Bad("invalid link");
  std::string body=unhex(hash,20);metadata::str(body,media.kind);metadata::fixed(body,media.id,4);metadata::str(body,media.title);metadata::str(body,media.date);metadata::str(body,media.overview);metadata::str(body,media.poster);
  if(!trim(call("INSERT INTO media_links (infohash,kind,tmdb_id,title,release_date,overview,poster) FORMAT RowBinary",{},body,d)).empty())throw std::runtime_error("unexpected media insert response");
 }
 std::string stats(Deadline d)override{
  return call("SELECT table,sum(rows) AS physical_rows,sum(bytes_on_disk) AS disk_bytes FROM system.parts WHERE active AND database='bitmagnet_rewrite' GROUP BY table ORDER BY table FORMAT JSONEachRow",{},"",d);
 }

 void index_files(const std::vector<Record>& rs,Deadline d)override{
  if(!file_index||rs.empty())return;
  std::string where;for(const auto& r:rs){if(!key_ok(r.id,20)||!key_ok(r.digest,32))throw Bad("invalid file key");if(!where.empty())where+=',';where+="(unhex('"+r.id+"'),unhex('"+r.digest+"'))";}
  auto done=call("SELECT DISTINCT lower(hex(infohash)) AS infohash,lower(hex(raw_sha256)) AS raw_sha256 FROM file_match_keys WHERE kind=0 AND (infohash,raw_sha256) IN ("+where+") FORMAT JSONEachRow",{},"",d);
  std::set<std::pair<std::string,std::string>> known;std::istringstream input(done);
  for(std::string line;std::getline(input,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();known.emplace(text(o.at("infohash")),text(o.at("raw_sha256")));}
  std::string body;
  auto flush=[&]{if(body.empty())return;if(!trim(call("INSERT INTO file_match_keys (kind,match_key,infohash,raw_sha256,file_index,size_bytes) FORMAT RowBinary",{},body,d)).empty())throw std::runtime_error("file index insert failed");body.clear();};
  for(const auto& r:rs){
   if(known.count({r.id,r.digest}))continue;
   std::string entry,ih=unhex(r.id,20),digest=unhex(r.digest,32);
   auto append=[&](uint8_t kind,const std::string& key,uint32_t ordinal,uint64_t size){metadata::fixed(entry,kind,1);entry+=key;entry+=ih;entry+=digest;metadata::fixed(entry,ordinal,4);metadata::fixed(entry,size,8);};
   for(const auto& k:crossfiles::keys(r.raw,r.paths))append(k.kind,unhex(k.hash,32),k.ordinal,k.size);
   // Last row is completion marker; partial failed inserts without marker are retried.
   append(0,std::string(32,'\0'),0,0);
   if(!body.empty()&&body.size()+entry.size()>8*1024*1024)flush();
   body+=entry;
  }flush();
 }
 std::string file_matches(const std::string& hash,uint32_t ordinal,Deadline d)override{
  if(!file_index)throw Bad("file matching disabled");
  Record query;query.id=hash;auto verified=existing({query},d);
  if(!verified.count(hash))throw Bad("source not indexed");
  auto data=call("SELECT DISTINCT kind,lower(hex(match_key)) AS key FROM file_match_keys WHERE infohash=unhex({hash:String}) AND raw_sha256=unhex({digest:String}) AND file_index={ordinal:UInt32} AND kind IN (1,2) FORMAT JSONEachRow",{{"param_hash",hash},{"param_digest",verified.at(hash)},{"param_ordinal",std::to_string(ordinal)}},"",d);
  std::string keys;std::istringstream in(data);
  for(std::string line;std::getline(in,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();auto kind=number(o.at("kind"));auto key=text(o.at("key"));if((kind!=1&&kind!=2)||!key_ok(key,32))throw std::runtime_error("invalid match key");if(!keys.empty())keys+=',';keys+="("+std::to_string(kind)+",unhex('"+key+"'))";}
  if(keys.empty())return "";
  auto candidates=call("SELECT lower(hex(infohash)) AS infohash,lower(hex(raw_sha256)) AS raw_sha256,file_index,size_bytes,max(kind) AS evidence FROM file_match_keys WHERE (kind,match_key) IN ("+keys+") AND infohash!=unhex({hash:String}) GROUP BY infohash,raw_sha256,file_index,size_bytes ORDER BY evidence DESC,infohash,file_index LIMIT 200 FORMAT JSONEachRow",{{"param_hash",hash}},"",d);
  std::vector<j::object> rows;std::vector<Record> ids;std::istringstream lines(candidates);
  for(std::string line;std::getline(lines,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();Record candidate;candidate.id=text(o.at("infohash"));if(!key_ok(candidate.id,20)||!key_ok(text(o.at("raw_sha256")),32)||rows.size()>=200)throw std::runtime_error("invalid match result");ids.push_back(std::move(candidate));rows.push_back(std::move(o));}
  if(ids.empty())return "";
  auto committed=existing(ids,d);std::string out;
  for(const auto& row:rows){auto id=text(row.at("infohash"));auto found=committed.find(id);if(found!=committed.end()&&found->second==text(row.at("raw_sha256")))out+=j::serialize(row)+"\n";}
  return out;
 }

};
struct Result{unsigned status;std::string body,type="text/plain";};
std::string ui_auth_header(const std::string& password,const std::string& user="bitmagnet"){
 if(password.empty())return "";
 if(password.size()<32||password.size()>128||password.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.")!=std::string::npos)throw std::runtime_error("invalid UI_PASSWORD");
 auto credential=user+":"+password;
 std::string encoded(4*((credential.size()+2)/3)+1,'\0');
 auto count=EVP_EncodeBlock(reinterpret_cast<unsigned char*>(encoded.data()),reinterpret_cast<const unsigned char*>(credential.data()),static_cast<int>(credential.size()));
 if(count<0)throw std::runtime_error("UI authentication encoding");
 encoded.resize(static_cast<size_t>(count));return "Basic "+encoded;
}
uint64_t ui_size(const j::value& v){
 if(!v.is_string())return number(v);
 auto s=text(v);uint64_t n=0;auto result=std::from_chars(s.data(),s.data()+s.size(),n);
 if(result.ec!=std::errc{}||result.ptr!=s.data()+s.size())throw std::runtime_error("invalid index size");return n;
}
std::vector<webui::Row> ui_rows(const std::string& data,unsigned max,bool descending=false){
 std::vector<webui::Row> rows;std::istringstream input(data);
 for(std::string line;std::getline(input,line);){
  if(trim(line).empty())continue;
  auto o=j::parse(line).as_object();auto hash=text(o.at("infohash")),name=text(o.at("name"));
  if(!webui::hash_valid(hash)||name.size()>16384||rows.size()>=max||(!rows.empty()&&(descending?rows.back().hash<=hash:rows.back().hash>=hash)))throw std::runtime_error("invalid search response");
  rows.push_back({std::move(hash),std::move(name),ui_size(o.at("size_bytes"))});
 }return rows;
}
// Bounded-cardinality observability; never log metadata, credentials, query strings or URLs.
std::mutex log_mutex;
void event_log(const char* level,const char* event,unsigned status=0,uint64_t duration_ms=0,const char* stage=""){
 std::lock_guard<std::mutex> guard(log_mutex);
 std::cerr<<j::serialize(j::object{{"level",level},{"event",event},{"message",event},{"status",status},{"duration_ms",duration_ms},{"stage",stage}})<<'\n';
}
std::string process_metrics(){
 struct rusage u{};if(getrusage(RUSAGE_SELF,&u)!=0)return "";
 double cpu=u.ru_utime.tv_sec+u.ru_utime.tv_usec/1e6+u.ru_stime.tv_sec+u.ru_stime.tv_usec/1e6;
 return "process_cpu_seconds_total "+std::to_string(cpu)+"\nprocess_max_resident_memory_bytes "+std::to_string(static_cast<uint64_t>(u.ru_maxrss)*1024)+"\n";
}
struct RouteMetrics {
 std::atomic<uint64_t> count{0}, errors{0}, micros{0}, bytes{0};
 std::atomic<uint64_t> buckets[8]{};
 void observe(unsigned status,uint64_t us,size_t n){
  ++count; if(status>=400)++errors;micros+=us;bytes+=n;
  constexpr uint64_t bounds[]={1000,10000,50000,100000,500000,1000000,5000000,30000000};
  for(size_t i=0;i<8;++i)if(us<=bounds[i])++buckets[i];
 }
 std::string render(const char* route)const{
  std::string label="{route=\""+std::string(route)+"\"}";
  std::string out="bitmagnet_rewrite_http_requests_total"+label+" "+std::to_string(count.load())+"\n";
  out+="bitmagnet_rewrite_http_errors_total"+label+" "+std::to_string(errors.load())+"\n";
  out+="bitmagnet_rewrite_http_request_bytes_total"+label+" "+std::to_string(bytes.load())+"\n";
  const char* bounds[]={"0.001","0.01","0.05","0.1","0.5","1","5","30"};
  for(size_t i=0;i<8;++i)out+="bitmagnet_rewrite_http_duration_seconds_bucket{route=\""+std::string(route)+"\",le=\""+bounds[i]+"\"} "+std::to_string(buckets[i].load())+"\n";
  out+="bitmagnet_rewrite_http_duration_seconds_bucket{route=\""+std::string(route)+"\",le=\"+Inf\"} "+std::to_string(count.load())+"\n";
  out+="bitmagnet_rewrite_http_duration_seconds_count"+label+" "+std::to_string(count.load())+"\n";
  out+="bitmagnet_rewrite_http_duration_seconds_sum"+label+" "+std::to_string(micros.load()/1e6)+"\n";return out;
 }
};

uint64_t decimal(const std::string& s,uint64_t max){
 uint64_t value=0;auto result=std::from_chars(s.data(),s.data()+s.size(),value);
 if(s.empty()||result.ec!=std::errc{}||result.ptr!=s.data()+s.size()||value>max)throw Bad("invalid number");return value;
}
std::string csrf_token(){
 unsigned char bytes[32];if(RAND_bytes(bytes,sizeof bytes)!=1)throw std::runtime_error("random generator unavailable");return hex(bytes,sizeof bytes);
}
std::string field(const j::object& o,const char* key,size_t max){
 auto* v=o.if_contains(key);if(!v||v->is_null())return "";auto s=text(*v);if(s.size()>max)throw std::runtime_error("media field limit");return s;
}
webui::Detail read_detail(const std::string& data,const std::string& hash,uint64_t offset){
 auto o=j::parse(trim(data)).as_object();
 webui::Detail result;result.row={text(o.at("infohash")),text(o.at("name")),ui_size(o.at("size_bytes"))};
 if(result.row.hash!=hash||result.row.name.size()>16384)throw std::runtime_error("invalid detail");
 if(!o.if_contains("total"))return result;
 result.layout_available=true;result.total=ui_size(o.at("total"));
 auto& parents=o.at("parents").as_array();auto& components=o.at("components").as_array();auto& nodes=o.at("nodes").as_array();auto& sizes=o.at("sizes").as_array();
 if(parents.size()!=components.size()||parents.size()>100000||nodes.size()!=sizes.size()||nodes.size()>50||offset>result.total||nodes.size()>result.total-offset)throw Bad("invalid file page or layout");
 size_t bytes=0;
 for(size_t i=0;i<nodes.size();++i){
  webui::FileRow f;f.size=ui_size(sizes[i]);auto node=ui_size(nodes[i]);if(!node)throw std::runtime_error("invalid file node");
  while(node){
   if(node>parents.size()||f.components.size()>=128)throw std::runtime_error("invalid parent");
   auto c=unhex(text(components[node-1]),max_raw);bytes+=c.size();if(bytes>512*1024)throw Bad("file page too large");
   // Display normalization is not a storage mutation; raw path bytes remain in S3.
   f.components.push_back(utf8(c));auto parent=ui_size(parents[node-1]);if(parent>=node)throw std::runtime_error("cyclic path");node=parent;
  }
  std::reverse(f.components.begin(),f.components.end());result.files.push_back(std::move(f));
 }
 return result;
}
webui::Media parse_media(const j::object& o,const std::string& kind,uint64_t id,bool external){
 webui::Media media;media.kind=kind;media.id=id;
 if((kind!="movie"&&kind!="tv")||!id||id>UINT32_MAX)throw Bad("invalid media");
 media.title=field(o,external?(kind=="movie"?"title":"name"):"title",4096);
 media.date=field(o,external?(kind=="movie"?"release_date":"first_air_date"):"release_date",32);
 media.overview=field(o,"overview",32768);media.poster=field(o,external?"poster_path":"poster",128);
 if(media.title.empty())throw std::runtime_error("missing media title");
 if(!webui::poster_valid(media.poster))media.poster="";
 return media;
}
webui::Media fetch_media(const std::string& token,const std::string& kind,uint64_t id,Deadline d){
 if((kind!="movie"&&kind!="tv")||!id||id>UINT32_MAX||token.empty()||token.size()>8192||token.find_first_of("\r\n")!=std::string::npos)throw Bad("invalid media request");
 auto r=request("GET","https://api.themoviedb.org/3/"+kind+"/"+std::to_string(id),"","","",{{"Authorization","Bearer "+token},{"Accept","application/json"}},d);
 if(r.status!=200||r.body.size()>1024*1024)throw std::runtime_error("TMDB request failed");
 auto o=j::parse(r.body).as_object();if(ui_size(o.at("id"))!=id)throw std::runtime_error("unexpected media ID");return parse_media(o,kind,id,true);
}

struct Backend{
 Objects& objects;Index& index;std::string auth,metrics_auth,ui_auth,admin_auth,csrf,tmdb_token;std::mutex writer,admin_writer;bool posters=false;std::atomic<uint64_t> accepted{0},replayed{0},failed{0};
 RouteMetrics ingest_metrics,search_metrics,ui_metrics;
 std::atomic<uint64_t> raw_bytes{0};
 Backend(Objects& o,Index& i,std::string token):objects(o),index(i),auth("Bearer "+token),metrics_auth("Bearer "+setting("METRICS_TOKEN",token.c_str())),ui_auth(ui_auth_header(setting("UI_PASSWORD",""))),admin_auth(ui_auth_header(setting("ADMIN_PASSWORD",""),"admin")),csrf(admin_auth.empty()?"":csrf_token()),tmdb_token(setting("TMDB_READ_TOKEN","")),posters(setting("TMDB_POSTERS","false")=="true"){
  auto password=setting("UI_PASSWORD",""),admin=setting("ADMIN_PASSWORD","");
  if(!password.empty()&&(password==token||"Bearer "+password==metrics_auth))throw std::runtime_error("UI_PASSWORD must be independent of API credentials");
  if(!admin.empty()&&(admin==password||admin==token||"Bearer "+admin==metrics_auth))throw std::runtime_error("ADMIN_PASSWORD must be independent");
 }
 bool matches(const std::string& supplied,const std::string& expected)const{return supplied.size()==expected.size()&&CRYPTO_memcmp(supplied.data(),expected.data(),expected.size())==0;}
 Result route(const std::string& method,const std::string& target,const std::string& authorization,const std::string& body){
  auto path=target.substr(0,target.find('?'));
  auto start=Clock::now();auto result=dispatch(method,target,authorization,body);
  auto us=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
  if(method=="POST"&&path=="/v1/metadata/batch"){
   ingest_metrics.observe(result.status,us,body.size());
   event_log(result.status>=500?"error":result.status>=400?"warn":"info","ingest_batch",result.status,us/1000);
  }else if(method=="GET"&&path=="/v1/torrents"){
   search_metrics.observe(result.status,us,0);
   if(result.status>=400)event_log(result.status>=500?"error":"warn","search_request",result.status,us/1000);
  }
  if(method=="GET"&&(path=="/ui"||path=="/"||path=="/ui/detail"||path=="/ui/matches"||path=="/admin")){
   ui_metrics.observe(result.status,us,0);
   if(result.status>=400)event_log(result.status>=500?"error":"warn","webui_request",result.status,us/1000);
  }
  return result;
 }
 Result browser(const std::string& method,const std::string& target,const std::string& authorization,Deadline d){
  constexpr const char* html="text/html; charset=utf-8";
  if(ui_auth.empty())return {404,"Web interface disabled; configure UI_PASSWORD.\n"};
  if(method!="GET")return {405,"method not allowed\n"};
  if(!matches(authorization,ui_auth))return {401,"authentication required\n"};
  std::string q,after;unsigned limit=25;webui::Filters filters;SearchOptions options;
  try{
   auto sep=target.find('?');auto params=query_params(sep==std::string::npos?"":target.substr(sep+1));
   for(const auto& [key,value]:params){(void)value;if(key!="q"&&key!="after"&&key!="limit"&&key!="min_mib"&&key!="max_mib"&&key!="files"&&key!="order")throw Bad("unknown UI parameter");}
   q=params["q"];after=params["after"];auto v=params["limit"];
   if(!v.empty()){if(v=="25")limit=25;else if(v=="50")limit=50;else if(v=="100")limit=100;else throw Bad("invalid page size");}
   if(q.size()>256||utf8(q)!=q||(!after.empty()&&!key_ok(after,20)))throw Bad("invalid search");
   filters.min_mib=params["min_mib"];filters.max_mib=params["max_mib"];filters.files=params["files"];
   if(!filters.min_mib.empty())options.min_bytes=decimal(filters.min_mib,UINT64_MAX/1048576)*1048576;
   if(!filters.max_mib.empty())options.max_bytes=decimal(filters.max_mib,UINT64_MAX/1048576)*1048576;
   if(options.min_bytes>options.max_bytes||(filters.files!=""&&filters.files!="single"&&filters.files!="multi"))throw Bad("invalid filter");
   auto order=params["order"];if(order!=""&&order!="asc"&&order!="desc")throw Bad("invalid order");
   options.files=filters.files;options.descending=filters.descending=order=="desc";
  }catch(...){return {400,webui::render("",25,{},false,false,"Invalid search parameters. Please try again."),html};}
  try{
   auto rows=ui_rows(index.filtered(q,after,limit+1,options,d),limit+1,options.descending);
   bool more=rows.size()>limit;if(more)rows.resize(limit);
   return {200,webui::render(q,limit,rows,more,!after.empty(),"",filters),html};
  }catch(const Bad&){return {400,webui::render(q,limit,{},false,!after.empty(),"These filters are not available for the selected index.",filters),html};}catch(...){return {503,webui::render(q,limit,{},false,!after.empty(),"Search temporarily unavailable. Please retry.",filters),html};}
 }

 Result file_page(const std::string& method,const std::string& target,const std::string& authorization,Deadline d){
  constexpr const char* html="text/html; charset=utf-8";
  if(ui_auth.empty())return {404,"Web interface disabled\n"};
  if(method!="GET")return {405,"method not allowed\n"};
  if(!matches(authorization,ui_auth))return {401,"authentication required\n"};
  try{
   auto p=query_params(target.find('?')==std::string::npos?"":target.substr(target.find('?')+1));auto hash=p["hash"];auto offset=p["offset"].empty()?0:decimal(p["offset"],100000);
   if(p.size()!=2||!key_ok(hash,20)||offset%50)throw Bad("invalid file page");
   auto data=index.details(hash,offset,d);if(trim(data).empty())return {404,webui::page("Not found","<p>That infohash is not indexed.</p>"),html};
   auto detail=read_detail(data,hash,offset);
   std::optional<webui::Media> media;std::string note="No confirmed TMDB association.";
   try{auto linked=index.media(hash,d);if(!trim(linked).empty()){auto o=j::parse(trim(linked)).as_object();media=parse_media(o,text(o.at("kind")),ui_size(o.at("tmdb_id")),false);}}catch(...){note="TMDB details temporarily unavailable.";event_log("warn","media_lookup_failed");}
   return {200,webui::detail(detail,media?&*media:nullptr,posters,offset,note),html};
  }catch(const Bad&){return {400,webui::page("Invalid file page","<p>The page is invalid or too large to display.</p>"),html};}catch(...){return {503,webui::page("Files unavailable","<p>Please retry later.</p>"),html};}
 }
 Result admin_page(const std::string& method,const std::string& path,const std::string& authorization,const std::string& body,Deadline d){
  constexpr const char* html="text/html; charset=utf-8";
  if(admin_auth.empty())return {404,"Administration disabled\n"};
  if(!matches(authorization,admin_auth))return {401,"authentication required\n"};
  if((path=="/admin"&&method!="GET")||(path=="/admin/tmdb"&&method!="POST"))return {405,"method not allowed\n"};
  std::string notice;unsigned status=200;
  if(path=="/admin/tmdb"){
   try{
    if(body.size()>2048)throw Bad("form limit");
    auto fields=query_params(body);auto hash=fields["hash"],kind=fields["kind"];auto id=decimal(fields["id"],UINT32_MAX);
    if(fields.size()!=4||!matches(fields["csrf"],csrf)||!key_ok(hash,20)||(kind!="movie"&&kind!="tv")||!id)throw Bad("invalid form or CSRF");
    if(tmdb_token.empty()||!index.media_ready(d))throw Bad("TMDB disabled");
    std::unique_lock<std::mutex> lock(admin_writer,std::try_to_lock);if(!lock.owns_lock())throw std::runtime_error("admin busy");
    if(trim(index.details(hash,0,d)).empty())throw Bad("torrent not found");
    auto media=fetch_media(tmdb_token,kind,id,std::min(d,Clock::now()+15s));
    index.link(hash,media,d);notice="TMDB association saved.";event_log("info","tmdb_link_saved",200);
   }catch(const Bad&){status=400;notice="Invalid request, unknown torrent, or TMDB integration unavailable.";event_log("warn","tmdb_link_rejected",400);}
   catch(...){status=503;notice="TMDB lookup or save failed; try again later.";event_log("error","tmdb_link_failed",503);}
  }
  std::vector<std::pair<std::string,std::string>> values{{"Dictionary",index.dictionary_status()},{"Inserted (this process)",std::to_string(accepted.load())},{"Replayed (this process)",std::to_string(replayed.load())},{"Failed batches",std::to_string(failed.load())},{"Raw bytes accepted",webui::size_label(raw_bytes.load())}};
  try{index.ping(d);values.emplace_back("ClickHouse","Healthy");}catch(...){values.emplace_back("ClickHouse","Unavailable");}
  try{objects.ping(d);values.emplace_back("Object storage","Healthy");}catch(...){values.emplace_back("Object storage","Unavailable");}
  try{
   std::istringstream input(index.stats(d));for(std::string line;std::getline(input,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();auto table=text(o.at("table"));if(values.size()>=40)break;values.emplace_back(table+" · active part rows",std::to_string(ui_size(o.at("physical_rows"))));values.emplace_back(table+" · disk bytes",webui::size_label(ui_size(o.at("disk_bytes"))));}
  }catch(...){values.emplace_back("Storage statistics","Unavailable");}
  bool ready=false;try{ready=index.media_ready(d);}catch(...){}
  return {status,webui::dashboard(values,ready&&!tmdb_token.empty(),csrf,notice),html};
 }


 Result match_page(const std::string& method,const std::string& target,const std::string& authorization,Deadline d){
  constexpr const char* html="text/html; charset=utf-8";
  if(ui_auth.empty())return {404,"Web interface disabled\n"};
  if(method!="GET")return {405,"method not allowed\n"};
  if(!matches(authorization,ui_auth))return {401,"authentication required\n"};
  try{
   auto p=query_params(target.find('?')==std::string::npos?"":target.substr(target.find('?')+1));auto hash=p["hash"];auto ordinal=decimal(p["file"],99999);
   if(p.size()!=2||!key_ok(hash,20))throw Bad("invalid file selection");
   auto data=index.file_matches(hash,static_cast<uint32_t>(ordinal),d);std::vector<webui::MatchRow> rows;std::istringstream in(data);
   for(std::string line;std::getline(in,line);){if(trim(line).empty())continue;auto o=j::parse(line).as_object();auto id=text(o.at("infohash"));auto file=ui_size(o.at("file_index")),evidence=ui_size(o.at("evidence"));if(!key_ok(id,20)||file>99999||(evidence!=1&&evidence!=2)||rows.size()>=200)throw std::runtime_error("invalid match");rows.push_back({id,file,ui_size(o.at("size_bytes")),evidence==2});}
   return {200,webui::matches(hash,ordinal,rows),html};
  }catch(const Bad&){return {400,webui::page("File matching unavailable","<p>Invalid selection, source not indexed or matching disabled.</p>"),html};}catch(...){return {503,webui::page("File matching unavailable","<p>Please retry later.</p>"),html};}
 }

 Result dispatch(const std::string& method,const std::string& target,const std::string& authorization,const std::string& body){
  auto sep=target.find('?');auto path=target.substr(0,sep);auto d=Clock::now()+90s;
  if(path=="/"||path=="/ui")return browser(method,target,authorization,d);
  if(path=="/ui/detail")return file_page(method,target,authorization,d);
  if(path=="/ui/matches")return match_page(method,target,authorization,d);
  if(path=="/admin"||path=="/admin/tmdb")return admin_page(method,path,authorization,body,d);
  if(method=="GET"&&path=="/healthz"){try{index.ping(d);objects.ping(d);return {200,"ok\n"};}catch(...){return {503,"not ready\n"};}}
  if(!matches(authorization,method=="GET"&&path=="/metrics"?metrics_auth:auth))return {401,"unauthorized\n"};
  if(method=="POST"&&path=="/v1/metadata/batch"){
   std::vector<Record> rs;try{rs=parse_batch(body);}catch(...){++failed;return {400,"invalid batch\n"};}
   std::unique_lock<std::mutex> lock(writer,std::try_to_lock);if(!lock.owns_lock()){++failed;return {503,"writer busy; retry identical batch\n"};}
   const char* stage="index_lookup";try{auto known=index.existing(rs,d);for(const auto& r:rs){auto it=known.find(r.id);if(it!=known.end()&&it->second!=r.digest)throw Conflict("hash conflict");}stage="file_index";index.index_files(rs,d);std::vector<Record> fresh;for(auto& r:rs)if(!known.count(r.id)){stage="object_write";objects.put(r,d);fresh.push_back(std::move(r));}if(!fresh.empty()){stage="index_insert";index.insert(fresh,d);}for(const auto& r:fresh)raw_bytes+=r.raw.size();accepted+=fresh.size();replayed+=rs.size()-fresh.size();return {200,j::serialize(j::object{{"inserted",fresh.size()},{"already_present",rs.size()-fresh.size()}}),"application/json"};}catch(const Conflict&){++failed;return {409,"infohash collision or conflicting raw metadata\n"};}catch(...){++failed;event_log("error","ingest_dependency_failure",503,0,stage);return {503,"dependency failure; retry identical batch\n"};}
  }
  if(method=="GET"&&path=="/metrics")return {200,"bitmagnet_rewrite_inserted_total "+std::to_string(accepted.load())+"\nbitmagnet_rewrite_replayed_total "+std::to_string(replayed.load())+"\nbitmagnet_rewrite_failed_batches_total "+std::to_string(failed.load())+"\nbitmagnet_rewrite_raw_bytes_inserted_total "+std::to_string(raw_bytes.load())+"\n# TYPE bitmagnet_rewrite_http_duration_seconds histogram\n"+ingest_metrics.render("ingest")+search_metrics.render("search")+ui_metrics.render("webui")+process_metrics(),"text/plain; version=0.0.4"};
  if(method=="GET"&&path=="/v1/torrents"){
   std::string q,after;unsigned limit=100;try{auto p=query_params(sep==std::string::npos?"":target.substr(sep+1));q=p["q"];after=p["after"];auto v=p["limit"];if(!v.empty()){if(v.size()>3||v.find_first_not_of("0123456789")!=std::string::npos)throw Bad("invalid limit");limit=static_cast<unsigned>(std::stoul(v));}if(limit<1||limit>200||q.size()>256||utf8(q)!=q||(!after.empty()&&!key_ok(after,20)))throw Bad("invalid query");}catch(...){return {400,"invalid query\n"};}
   try{return {200,index.search(q,after,limit,d),"application/x-ndjson"};}catch(...){return {503,"query failed\n"};}
  }return {404,"not found\n"};
 }
};
void serve(int fd,Backend& app){net::io_context ctx;beast::tcp_stream stream(ctx);beast::error_code ec;stream.socket().assign(tcp::v4(),fd,ec);if(ec){::close(fd);return;}beast::flat_buffer buffer;http::request_parser<http::string_body> parser;parser.header_limit(8192);parser.body_limit(max_body);stream.expires_after(30s);http::async_read(stream,buffer,parser,[&](beast::error_code e,size_t){ec=e;});ctx.run();if(ec)return;auto req=parser.release();Result result;try{result=app.route(std::string(req.method_string()),std::string(req.target()),std::string(req[http::field::authorization]),req.body());}catch(...){result={500,"internal error\n"};}http::response<http::string_body> res{static_cast<http::status>(result.status),req.version()};res.set(http::field::content_type,result.type);auto route_path=std::string(req.target());route_path=route_path.substr(0,route_path.find('?'));if(route_path=="/"||route_path=="/ui"||route_path=="/ui/detail"||route_path=="/ui/matches"||route_path=="/admin"||route_path=="/admin/tmdb"){bool admin=route_path=="/admin"||route_path=="/admin/tmdb";res.set("Content-Security-Policy","default-src 'none'; img-src https://image.tmdb.org; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'");res.set("X-Content-Type-Options","nosniff");res.set("Referrer-Policy","no-referrer");res.set("Cache-Control","no-store");if(result.status==401)res.set(http::field::www_authenticate,admin?"Basic realm=\"Bitmagnet administration\", charset=\"UTF-8\"":"Basic realm=\"Bitmagnet search\", charset=\"UTF-8\"");if(result.status==405)res.set(http::field::allow,route_path=="/admin/tmdb"?"POST":"GET");}res.keep_alive(false);res.body()=std::move(result.body);res.prepare_payload();ctx.restart();stream.expires_after(15s);http::async_write(stream,res,[&](beast::error_code,size_t){});ctx.run();stream.socket().shutdown(tcp::socket::shutdown_both,ec);}
struct FakeObjects:Objects{int puts=0;bool fail=false;void put(const Record&,Deadline)override{++puts;if(fail)throw std::runtime_error("fake");}void ping(Deadline)override{if(fail)throw std::runtime_error("fake");}};
struct FakeIndex:Index{Headers rows;int inserts=0;bool fail=false;Headers existing(const std::vector<Record>&,Deadline)override{return rows;}void insert(const std::vector<Record>& rs,Deadline)override{if(fail)throw std::runtime_error("fake");++inserts;for(auto& r:rs)rows[r.id]=r.digest;}std::string search(const std::string&,const std::string&,unsigned,Deadline)override{return "{}\n";}void ping(Deadline)override{}};
void check(bool yes,const char* s){if(!yes)throw std::runtime_error(s);}
int self_test(){std::string raw="d6:lengthi1e4:name7:fixturee",id=sha1(raw);j::object item{{"infohash",id},{"raw_hex",hex(reinterpret_cast<const unsigned char*>(raw.data()),raw.size())},{"name_hex","66697874757265"},{"size_bytes",1}};auto body=j::serialize(j::object{{"version",1},{"records",j::array{item,item}}});check(parse_batch(body).size()==1,"dedup");FakeObjects o;FakeIndex i;Backend b(o,i,"test");auto send=[&](std::string auth="Bearer test"){return b.route("POST","/v1/metadata/batch",auth,body).status;};check(send("")==401,"auth");o.fail=true;check(send()==503&&i.inserts==0,"object failure");o.fail=false;i.fail=true;check(send()==503&&i.rows.empty(),"index failure");i.fail=false;check(send()==200&&i.inserts==1,"insert");auto puts=o.puts;check(send()==200&&i.inserts==1&&o.puts==puts,"replay");i.rows[id]="conflict";check(send()==409,"collision");item["raw_hex"]="6465";check(b.route("POST","/v1/metadata/batch","Bearer test",j::serialize(j::object{{"version",1},{"records",j::array{item}}})).status==400,"wrong hash");check(b.route("GET","/v1/torrents?limit=201","Bearer test","").status==400,"limit");check(b.route("GET","/v1/torrents?q=a%26b","Bearer test","").status==200,"query");check(utf8("\xff")=="\xef\xbf\xbd","utf8");std::cout<<"backend self-test passed\n";return 0;}
int main(int argc,char** argv){try{if(argc==2&&std::string(argv[1])=="--self-test")return self_test();std::signal(SIGPIPE,SIG_IGN);if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK)throw std::runtime_error("curl init");auto token=required("INGEST_TOKEN");if(token.size()<32)throw std::runtime_error("token requires 32 characters");if(const char* mt=std::getenv("METRICS_TOKEN");mt&&std::string(mt).size()<32)throw std::runtime_error("metrics token requires 32 characters");S3 s3;s3.init();ClickHouse ch;ch.init();Backend app(s3,ch,token);int listener=::socket(AF_INET,SOCK_STREAM,0);if(listener<0)throw std::runtime_error("socket");int on=1;::setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&on,sizeof on);sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_ANY);auto port=setting("BACKEND_PORT","8080");if(port.empty()||port.size()>5||port.find_first_not_of("0123456789")!=std::string::npos||std::stoul(port)<1||std::stoul(port)>65535)throw std::runtime_error("invalid BACKEND_PORT");addr.sin_port=htons(static_cast<unsigned short>(std::stoul(port)));if(::bind(listener,reinterpret_cast<sockaddr*>(&addr),sizeof addr)<0||::listen(listener,64)<0)throw std::runtime_error("listen failed");event_log("info","backend_started");std::vector<std::thread> threads;for(int n=0;n<4;++n)threads.emplace_back([&]{for(;;){int fd=::accept(listener,nullptr,nullptr);if(fd<0)continue;try{serve(fd,app);}catch(...){event_log("error","connection_failed");}}});for(auto& t:threads)t.join();return 0;}catch(const std::exception& e){(void)e;event_log("error","backend_stopped");return 1;}}
