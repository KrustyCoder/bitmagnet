#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace metadata {
inline constexpr uint8_t version=1;
// Immutable IDs, one-based. Zero means consume the next literal. Never reorder.
inline const std::vector<std::string> dictionary={"Movie","movie","MOVIE","Movies","movies","Season","season","Episode","episode","Subtitles","subtitles","Subs","subs","Sample","sample","English","Dutch","German","French","Spanish","1080p","720p","2160p","480p","BluRay","BLURAY","bluray","WEB","WEBRip","WEB-DL","HDR","HDR10","DV","HEVC","AVC","x264","x265","H264","H265","AAC","AC3","DTS","FLAC","Atmos","REMUX","Remux","REPACK","PROPER","MULTI","Dual","Audio","audio","Video","video","Complete","complete","Collection","collection","Disc","disc","Bonus","Extras","extras","mkv","mp4","avi","srt","ass","nfo","txt","jpg","png","zip","rar","pdf","mp3","flac","iso","epub","README","readme",".","_","-"," ","(",")","[","]","/"};
struct Encoded { std::vector<uint8_t> ids; std::vector<std::string> literals; };
inline bool word(unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c>=128;}
inline Encoded encode(std::string_view input){
 static const auto ids=[](){std::map<std::string_view,uint8_t> out;for(size_t i=0;i<dictionary.size();++i)out.emplace(dictionary[i],static_cast<uint8_t>(i+1));return out;}();
 Encoded result;
 for(size_t i=0;i<input.size();){
  size_t end=i+1;if(word(static_cast<unsigned char>(input[i])))while(end<input.size()&&word(static_cast<unsigned char>(input[end])))++end;
  auto part=input.substr(i,end-i);auto it=ids.find(part);
  if(it!=ids.end())result.ids.push_back(it->second);
  else if(!result.ids.empty()&&result.ids.back()==0)result.literals.back().append(part.data(),part.size());
  else{result.ids.push_back(0);result.literals.emplace_back(part);}
  i=end;
 }
 return result;
}
inline std::string decode(const Encoded& value){
 std::string out;size_t literal=0;
 for(auto id:value.ids){if(id==0){if(literal>=value.literals.size())throw std::runtime_error("missing literal");out+=value.literals[literal++];}else{if(id>dictionary.size())throw std::runtime_error("unknown token");out+=dictionary[id-1];}}
 if(literal!=value.literals.size())throw std::runtime_error("unused literal");return out;
}
// Bounded parser: exact string bytes, no filesystem access, no implicit normalization.
struct Value{
 enum Kind{str,integer,list,dict} kind=str;
 std::string_view text;uint64_t magnitude=0;bool negative=false;
 std::vector<Value> children;std::vector<std::string_view> keys;
 const Value* get(std::string_view key)const{if(kind!=dict)return nullptr;for(size_t i=0;i<keys.size();++i)if(keys[i]==key)return &children[i];return nullptr;}
};
class Parser{
 std::string_view input;size_t pos=0,nodes=0;
 char peek()const{if(pos>=input.size())throw std::runtime_error("truncated bencode");return input[pos];}
 uint64_t digits(char terminator){
  uint64_t n=0;size_t start=pos;
  while(peek()!=terminator){char c=peek();if(c<'0'||c>'9'||n>(std::numeric_limits<uint64_t>::max()-static_cast<unsigned>(c-'0'))/10)throw std::runtime_error("invalid bencode number");n=n*10+static_cast<unsigned>(c-'0');++pos;}
  if(pos==start||(pos-start>1&&input[start]=='0'))throw std::runtime_error("noncanonical number");++pos;return n;
 }
 std::string_view string(){auto n=digits(':');if(n>input.size()-pos)throw std::runtime_error("truncated string");auto s=input.substr(pos,static_cast<size_t>(n));pos+=static_cast<size_t>(n);return s;}
 Value read(unsigned depth){
  if(depth>32||++nodes>100000)throw std::runtime_error("metadata complexity limit");
  Value v;char c=peek();
  if(c=='i'){++pos;v.kind=Value::integer;if(peek()=='-'){v.negative=true;++pos;}v.magnitude=digits('e');if(v.negative&&!v.magnitude)throw std::runtime_error("negative zero");}
  else if(c=='l'||c=='d'){++pos;v.kind=c=='l'?Value::list:Value::dict;std::map<std::string_view,bool> seen;while(peek()!='e'){if(c=='d'){auto key=string();if(!seen.emplace(key,true).second)throw std::runtime_error("duplicate dictionary key");v.keys.push_back(key);}v.children.push_back(read(depth+1));}++pos;}
  else if(c>='0'&&c<='9')v.text=string();
  else throw std::runtime_error("invalid bencode");
  return v;
 }
public:
 explicit Parser(std::string_view data):input(data){}
 Value parse(){auto v=read(0);if(pos!=input.size()||v.kind!=Value::dict)throw std::runtime_error("expected info dictionary");return v;}
};
struct PathNode{uint32_t parent;Encoded component;};
struct File{uint32_t node;uint64_t size;};
struct Layout{std::vector<PathNode> nodes;std::vector<File> files;};
inline uint64_t length(const Value* v){if(!v||v->kind!=Value::integer||v->negative)throw std::runtime_error("invalid file length");return v->magnitude;}
inline Layout extract(std::string_view raw){
 auto info=Parser(raw).parse();auto name=info.get("name");
 if(!name||name->kind!=Value::str||name->text.empty())throw std::runtime_error("missing name");
 Layout out;std::map<std::pair<uint32_t,std::string>,uint32_t> known;
 auto node=[&](uint32_t parent,std::string_view component){
  if(component.empty())throw std::runtime_error("empty path component");
  auto key=std::make_pair(parent,std::string(component));auto found=known.find(key);if(found!=known.end())return found->second;
  if(out.nodes.size()>=100000)throw std::runtime_error("path node limit");
  auto id=static_cast<uint32_t>(out.nodes.size()+1);known.emplace(std::move(key),id);out.nodes.push_back({parent,encode(component)});return id;
 };
 if(auto files=info.get("files")){
  if(info.get("length")||files->kind!=Value::list||files->children.empty())throw std::runtime_error("invalid multifile layout");
  for(const auto& file:files->children){
   auto path=file.get("path");if(file.kind!=Value::dict||!path||path->kind!=Value::list||path->children.empty()||path->children.size()>128)throw std::runtime_error("invalid file path");
   uint32_t parent=0;for(const auto& part:path->children){if(part.kind!=Value::str)throw std::runtime_error("invalid path component");parent=node(parent,part.text);}
   out.files.push_back({parent,length(file.get("length"))});
  }
 }else out.files.push_back({node(0,name->text),length(info.get("length"))});
 return out;
}
inline std::vector<std::string> path(const Layout& l,uint32_t id){
 std::vector<std::string> parts;while(id){if(id>l.nodes.size()||parts.size()>=128)throw std::runtime_error("invalid parent reference");const auto& n=l.nodes[id-1];if(n.parent>=id)throw std::runtime_error("cyclic path");parts.push_back(decode(n.component));id=n.parent;}std::reverse(parts.begin(),parts.end());return parts;
}
// ClickHouse RowBinary: unsigned LEB128 lengths and little-endian fixed integers.
inline void varint(std::string& out,uint64_t n){while(n>=128){out.push_back(static_cast<char>((n&127)|128));n>>=7;}out.push_back(static_cast<char>(n));}
inline void fixed(std::string& out,uint64_t n,unsigned bytes){for(unsigned i=0;i<bytes;++i){out.push_back(static_cast<char>(n&255));n>>=8;}}
inline void str(std::string& out,std::string_view s){varint(out,s.size());out.append(s.data(),s.size());}
inline void ids(std::string& out,const Encoded& e){varint(out,e.ids.size());for(auto id:e.ids)out.push_back(static_cast<char>(id));}
inline void literals(std::string& out,const Encoded& e){varint(out,e.literals.size());for(const auto& s:e.literals)str(out,s);}
inline void layout(std::string& out,const Layout& l){
 varint(out,l.nodes.size());for(const auto& n:l.nodes)fixed(out,n.parent,4);
 varint(out,l.nodes.size());for(const auto& n:l.nodes)ids(out,n.component);
 varint(out,l.nodes.size());for(const auto& n:l.nodes)literals(out,n.component);
 varint(out,l.files.size());for(const auto& f:l.files)fixed(out,f.node,4);
 varint(out,l.files.size());for(const auto& f:l.files)fixed(out,f.size,8);
}
}
