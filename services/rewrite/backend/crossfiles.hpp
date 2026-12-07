#pragma once
#include "adaptive_dictionary.hpp"
namespace crossfiles {
struct Key {uint8_t kind;std::string hash;uint32_t ordinal;uint64_t size;};
// v1 pieces cover the concatenated file stream. Strong evidence only for complete,
// isolated piece spans. Never infer equality from a shared boundary piece.
inline std::vector<Key> keys(std::string_view raw,const metadata::Layout& layout){
 auto info=metadata::Parser(raw).parse();auto files=info.get("files");
 auto pieces=info.get("pieces"),len=info.get("piece length");
 uint64_t total=0;for(const auto& f:layout.files){if(f.size>UINT64_MAX-total)throw std::runtime_error("file size overflow");total+=f.size;}
 uint64_t plen=0;if(len&&len->kind==metadata::Value::integer&&!len->negative)plen=len->magnitude;
 uint64_t expected=plen?total/plen+(total%plen!=0):0;
 bool valid_pieces=plen&&pieces&&pieces->kind==metadata::Value::str&&pieces->text.size()%20==0&&expected==pieces->text.size()/20;
 std::vector<Key> out;uint64_t offset=0;
 for(size_t i=0;i<layout.files.size();++i){
  const auto& f=layout.files[i];auto end=offset+f.size;
  auto source=files?&files->children.at(i):&info;auto attr=source->get("attr");
  bool excluded=(attr&&attr->kind==metadata::Value::str&&(attr->text.find('p')!=std::string_view::npos||attr->text.find('l')!=std::string_view::npos))||source->get("symlink path");
  if(f.size&&!excluded){
   auto path=metadata::path(layout,f.node);if(path.empty())throw std::runtime_error("empty file path");
   auto name=path.back();for(auto& c:name)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
   std::string bytes="name-size-v1";metadata::fixed(bytes,f.size,8);metadata::str(bytes,name);
   out.push_back({1,adaptive::digest(bytes),static_cast<uint32_t>(i),f.size});
   if(valid_pieces&&offset%plen==0&&(end%plen==0||end==total)){
    uint64_t start=offset/plen,n=f.size/plen+(f.size%plen!=0);
    if(start<=expected&&n<=expected-start){
     std::string content="isolated-v1-pieces";metadata::fixed(content,f.size,8);metadata::fixed(content,plen,8);
     content.append(pieces->text.substr(static_cast<size_t>(start)*20,static_cast<size_t>(n)*20));
     out.push_back({2,adaptive::digest(content),static_cast<uint32_t>(i),f.size});
    }
   }
  }offset=end;
 }
 return out;
}
}
