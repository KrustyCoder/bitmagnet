#include "webui.hpp"
#include "webui_extra.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
void require(bool result,const char* message){if(!result)throw std::runtime_error(message);}
int main(){
 using namespace webui;
 const std::string hash(40,'a');
 require(escape("<&\"'>")=="&lt;&amp;&quot;&#39;&gt;","HTML escaping");
 require(url_encode("a&?= é")=="a%26%3F%3D%20%C3%A9","URL escaping");
 require(size_label(1024)=="1.0 KiB","size");
 require(size_label(UINT64_MAX)=="15.9 EiB","large size");
 auto html=render("\"><script>alert(1)</script>",25,{{hash,"<img src=x onerror=alert(1)>",1024}},true,true);
 require(html.find("<script")==std::string::npos&&html.find("<img")==std::string::npos,"XSS");
 require(html.find("&lt;img src=x onerror=alert(1)&gt;")!=std::string::npos,"escaped result");
 require(html.find("after="+hash)!=std::string::npos,"cursor");
 require(html.find("First page")!=std::string::npos,"reset");
 require(render("",25,{},false,false).find("No matching records")!=std::string::npos,"empty");
 require(render("",25,{},false,false,"unavailable").find("role=\"alert\"")!=std::string::npos,"error");
 require(render("",25,{{"bad\"","not shown",1}},true,false).find("not shown")==std::string::npos,"unsafe hash");
 require(poster_valid("/aBc123.jpg")&&!poster_valid("/../a.jpg")&&!poster_valid("https://evil.example/a.jpg"),"poster validation");
 Filters f;f.min_mib="10";f.files="multi";f.descending=true;
 auto filtered=render("Movie",25,{{hash,"Test",10}},true,false,"",f);
 require(filtered.find("min_mib=10")!=std::string::npos&&filtered.find("files=multi")!=std::string::npos&&filtered.find("order=desc")!=std::string::npos,"filter cursor");
 Detail d;d.row={hash,"<Title>",1024};d.total=51;d.layout_available=true;d.files.push_back({{"Folder","<file>"},10});
 Media media{"movie","<Movie>","2025","<overview>","/abc.jpg",1};
 auto page=detail(d,&media,true,0);
 require(page.find("&lt;file&gt;")!=std::string::npos&&page.find("offset=1")!=std::string::npos,"file display");
 require(page.find("https://image.tmdb.org/t/p/w342/abc.jpg")!=std::string::npos&&page.find("&lt;Movie&gt;")!=std::string::npos,"media display");
 require(detail(d,&media,false,0).find("<img")==std::string::npos,"poster disabled");
 require(dashboard({{"test","<unsafe>"}},true,"nonce").find("&lt;unsafe&gt;")!=std::string::npos,"admin escaping");
 std::vector<Row> rows;for(unsigned i=0;i<25;++i)rows.push_back({hash,"Synthetic Movie.2025.1080p.BluRay.x265."+std::to_string(i),123456789});
 auto start=std::chrono::steady_clock::now();size_t bytes=0;
 for(unsigned i=0;i<1000;++i)bytes+=render("Movie",25,rows,false,false).size();
 auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
 std::cout<<"25 synthetic results: "<<bytes/1000<<" HTML bytes; 1000 renders "<<elapsed<<" us (not end-to-end benchmark)\n";
 std::cout<<"native UI tests passed\n";
}
