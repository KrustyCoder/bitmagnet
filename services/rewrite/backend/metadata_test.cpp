#include "metadata.hpp"
#include <zstd.h>
#include <iostream>
#include <random>
#include <stdexcept>
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
size_t compressed(const std::string& bytes){std::string out(ZSTD_compressBound(bytes.size()),'\0');auto n=ZSTD_compress(out.data(),out.size(),bytes.data(),bytes.size(),3);if(ZSTD_isError(n))throw std::runtime_error("compression");return n;}
int main(){
 using namespace metadata;
 for(const auto& s:std::vector<std::string>{"Movie.2025.1080p.BluRay.x265.mkv","movie/Movie//Subtitles", "Caf\xc3\xa9",std::string("x\0\xff",3),"","UnknownRareWord","WEB-DL"}){
  check(decode(encode(s))==s,"roundtrip");
 }
 auto a=encode("Movie.1080p.mkv"),b=encode("Movie.2160p.mkv");check(a.ids.front()!=0&&a.ids.front()==b.ids.front(),"shared word ID");
 std::mt19937 rng(1);for(unsigned n=0;n<1000;++n){std::string random(n%128,'\0');for(auto& c:random)c=static_cast<char>(rng()&255);check(decode(encode(random))==random,"random byte roundtrip");}
 auto l=extract("d5:filesld6:lengthi1e4:pathl9:Subtitles11:English.srteed6:lengthi2e4:pathl9:Subtitles9:Dutch.srteee4:name5:Moviee");
 check(l.nodes.size()==3&&l.files.size()==2,"shared folder");check(l.nodes[1].parent==l.nodes[2].parent,"same folder id");check(path(l,l.files[0].node)==std::vector<std::string>{"Subtitles","English.srt"},"path 1");check(path(l,l.files[1].node)==std::vector<std::string>{"Subtitles","Dutch.srt"}&&l.files[1].size==2,"path 2");
 auto single=extract("d6:lengthi1e4:name5:Moviee");check(path(single,single.files[0].node)==std::vector<std::string>{"Movie"},"single");
 for(auto bad:{"d4:name5:Moviee","d6:lengthi-1e4:name5:Moviee","d6:lengthi1e4:name5:Movieeextra","d6:lengthi1e4:name5:Movie4:name5:Moviee"}){bool rejected=false;try{extract(bad);}catch(...){rejected=true;}check(rejected,"malformed metadata accepted");}
 std::string plain,encoded;
 for(unsigned i=0;i<10000;++i){auto s="Movie."+std::to_string(1900+i)+".1080p.BluRay.x265.mkv";str(plain,s);auto e=encode(s);ids(encoded,e);literals(encoded,e);}
 std::cout<<"synthetic title stream (10000): raw="<<plain.size()<<" encoded="<<encoded.size()<<" raw_zstd="<<compressed(plain)<<" encoded_zstd="<<compressed(encoded)<<"\n";
 std::cout<<"metadata codec tests passed\n";
}
