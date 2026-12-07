#include "adaptive_dictionary.hpp"
#include "crossfiles.hpp"
#include <iostream>
void require(bool v,const char* s){if(!v)throw std::runtime_error(s);}
std::string bstr(const std::string& s){return std::to_string(s.size())+":"+s;}
std::string single(const std::string& name,const std::string& pieces,uint64_t length=4,uint64_t plen=4){return "d6:lengthi"+std::to_string(length)+"e4:name"+bstr(name)+"12:piece lengthi"+std::to_string(plen)+"e6:pieces"+bstr(pieces)+"e";}
std::string entry(const std::string& name,uint64_t length){return "d6:lengthi"+std::to_string(length)+"e4:pathl"+bstr(name)+"ee";}
std::string multi(const std::string& first,uint64_t first_len,const std::string& second,uint64_t second_len,const std::string& pieces){return "d5:filesl"+entry(first,first_len)+entry(second,second_len)+"e4:name3:Set12:piece lengthi4e6:pieces"+bstr(pieces)+"e";}
std::string key(const std::vector<crossfiles::Key>& keys,unsigned kind,unsigned ordinal){for(const auto& k:keys)if(k.kind==kind&&k.ordinal==ordinal)return k.hash;return "";}
int main(){
 adaptive::Trainer trainer;
 auto layout=metadata::extract("d5:filesld6:lengthi1e4:pathl10:LinuxBuild8:test.isoeed6:lengthi2e4:pathl10:LinuxBuild9:other.isoeee4:name5:Moviee");
 // Repeated custom vocabulary is learned, old dictionary remains immutable.
 for(unsigned i=0;i<1024;++i)trainer.add("LinuxBuild.SpecialRelease",layout);
 auto learned=trainer.train();adaptive::Dictionary seed;
 require(learned.hash!=seed.hash&&learned.ids.count("LinuxBuild"),"training");
 auto encoded=learned.encode("LinuxBuild.SpecialRelease / Unknown");
 require(learned.decode(encoded)=="LinuxBuild.SpecialRelease / Unknown","round trip");
 require(seed.decode(seed.encode("LinuxBuild"))=="LinuxBuild","old dictionary");
 require(trainer.train().hash==learned.hash,"deterministic dictionary");
 auto tree=learned.encode_layout(layout);require(learned.decode(tree.nodes.front().component)=="LinuxBuild","directory training");
 std::string a(20,'a'),b(20,'b'),c(20,'c');
 auto source=single("linux.iso",a);
 auto collection=multi("renamed.iso",4,"other.iso",4,a+b);
 auto s=crossfiles::keys(source,metadata::extract(source)),t=crossfiles::keys(collection,metadata::extract(collection));
 require(!key(s,2,0).empty()&&key(s,2,0)==key(t,2,0),"same file across renamed torrents");
 require(key(s,1,0)!=key(t,1,0),"name candidate distinct");
 auto same_name=single("LINUX.ISO",c);auto u=crossfiles::keys(same_name,metadata::extract(same_name));
 require(key(s,1,0)==key(u,1,0)&&key(s,2,0)!=key(u,2,0),"different contents with same name/size");
 auto boundary=multi("prefix",1,"linux.iso",4,a+b);auto v=crossfiles::keys(boundary,metadata::extract(boundary));
 require(key(v,2,1).empty()&&key(v,1,1)==key(s,1,0),"unaligned file only candidate");
 auto malformed=single("linux.iso",a+b);require(key(crossfiles::keys(malformed,metadata::extract(malformed)),2,0).empty(),"wrong piece count");
 auto partial=single("tiny.iso",a,3);auto mixed=multi("tiny.iso",3,"other",1,a);
 require(!key(crossfiles::keys(partial,metadata::extract(partial)),2,0).empty()&&key(crossfiles::keys(mixed,metadata::extract(mixed)),2,0).empty(),"shared final piece rejected");
 std::cout<<"adaptive dictionary and cross-file tests passed\n";
}
