#pragma once
#include "metadata.hpp"
#include <openssl/sha.h>
#include <set>
#include <unordered_map>
namespace adaptive {
inline std::string digest(std::string_view input){
 unsigned char bytes[SHA256_DIGEST_LENGTH];SHA256(reinterpret_cast<const unsigned char*>(input.data()),input.size(),bytes);
 std::string out;const char* h="0123456789abcdef";for(auto c:bytes){out+=h[c>>4];out+=h[c&15];}return out;
}
inline std::string identity(const std::vector<std::string>& words){
 std::string bytes="bitmagnet-word-dictionary-v1";metadata::varint(bytes,words.size());for(const auto& w:words)metadata::str(bytes,w);return digest(bytes);
}
struct Dictionary {
 std::vector<std::string> words;std::unordered_map<std::string,uint8_t> ids;std::string hash;
 explicit Dictionary(std::vector<std::string> values=metadata::dictionary):words(std::move(values)){
  if(words.empty()||words.size()>255)throw std::runtime_error("dictionary size");
  for(size_t i=0;i<words.size();++i)if(words[i].empty()||words[i].size()>64||!ids.emplace(words[i],static_cast<uint8_t>(i+1)).second)throw std::runtime_error("invalid dictionary");
  hash=identity(words);
 }
 metadata::Encoded encode(std::string_view value)const{
  metadata::Encoded out;
  for(size_t i=0;i<value.size();){
   size_t end=i+1;if(metadata::word(static_cast<unsigned char>(value[i])))while(end<value.size()&&metadata::word(static_cast<unsigned char>(value[end])))++end;
   auto part=value.substr(i,end-i);auto it=ids.find(std::string(part));
   if(it!=ids.end())out.ids.push_back(it->second);
   else if(!out.ids.empty()&&out.ids.back()==0)out.literals.back().append(part.data(),part.size());
   else{out.ids.push_back(0);out.literals.emplace_back(part);}
   i=end;
  }return out;
 }
 std::string decode(const metadata::Encoded& e)const{
  std::string out;size_t pos=0;for(auto id:e.ids){if(id){if(id>words.size())throw std::runtime_error("bad learned ID");out+=words[id-1];}else{if(pos>=e.literals.size())throw std::runtime_error("missing literal");out+=e.literals[pos++];}}
  if(pos!=e.literals.size())throw std::runtime_error("unused literal");return out;
 }
 metadata::Layout encode_layout(const metadata::Layout& fixed)const{
  metadata::Layout result;result.files=fixed.files;result.nodes.reserve(fixed.nodes.size());
  for(const auto& n:fixed.nodes)result.nodes.push_back({n.parent,encode(metadata::decode(n.component))});return result;
 }
};
class Trainer {
 std::map<std::string,uint32_t> counts;
 std::set<std::string> seed{metadata::dictionary.begin(),metadata::dictionary.end()};
 uint64_t records=0;
 static constexpr size_t max_words=32768, max_sample_bytes=65536;
 void observe(std::string_view s,size_t& budget){
  if(s.size()>budget)return;budget-=s.size();
  for(size_t i=0;i<s.size();){
   size_t end=i+1;if(metadata::word(static_cast<unsigned char>(s[i])))while(end<s.size()&&metadata::word(static_cast<unsigned char>(s[end])))++end;
   auto part=s.substr(i,end-i);i=end;
   if(part.size()<3||part.size()>64||!std::all_of(part.begin(),part.end(),[](unsigned char c){return c>=32&&c<127;}))continue;
   std::string key(part);if(seed.count(key))continue;auto it=counts.find(key);
   if(it!=counts.end()){if(it->second<UINT32_MAX)++it->second;}
   else if(counts.size()<max_words)counts.emplace(std::move(key),1);
  }
 }
public:
 void add(std::string_view title,const metadata::Layout& layout){
  size_t budget=max_sample_bytes;observe(title,budget);
  for(const auto& node:layout.nodes){if(!budget)break;observe(metadata::decode(node.component),budget);}
  ++records;
 }
 bool ready(uint64_t interval)const{return records>=interval;}
 Dictionary train()const{
  struct Candidate{std::string word;uint64_t score;};
  std::vector<Candidate> ranked;for(const auto& [word,n]:counts)if(n>=4){
   // Conservative uncompressed heuristic: one byte ID and dictionary entry overhead.
   uint64_t gain=uint64_t(n)*(word.size()-1), cost=word.size()+8;
   if(gain>cost)ranked.push_back({word,gain-cost});
  }
  std::sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){return a.score!=b.score?a.score>b.score:a.word<b.word;});
  auto words=metadata::dictionary;for(const auto& c:ranked){if(words.size()==255)break;words.push_back(c.word);}
  return Dictionary(std::move(words));
 }
 void reset(){counts.clear();records=0;}
};
}
