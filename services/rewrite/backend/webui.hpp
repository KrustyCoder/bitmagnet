#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace webui {
struct Row{std::string hash,name;uint64_t size;};
struct Filters{std::string min_mib,max_mib,files;bool descending=false;};
inline std::string escape(std::string_view input){
 std::string out;out.reserve(input.size());
 for(char c:input){switch(c){case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;case '"':out+="&quot;";break;case '\'':out+="&#39;";break;default:if(static_cast<unsigned char>(c)<32&&c!='\n'&&c!='\t')out+="&#xfffd;";else out+=c;}}
 return out;
}
inline std::string url_encode(std::string_view s){
 std::string out;const char* h="0123456789ABCDEF";
 for(unsigned char c:s){if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')out+=static_cast<char>(c);else{out+='%';out+=h[c>>4];out+=h[c&15];}}
 return out;
}
inline bool hash_valid(std::string_view s){if(s.size()!=40)return false;for(char c:s)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;return true;}
inline std::string size_label(uint64_t n){
 const char* units[]={"B","KiB","MiB","GiB","TiB","PiB","EiB"};
 uint64_t scale=1;unsigned unit=0;
 while(unit<6&&n/scale>=1024){scale*=1024;++unit;}
 if(!unit)return std::to_string(n)+" B";
 return std::to_string(n/scale)+"."+std::to_string((n%scale)/(scale/10))+" "+units[unit];
}
inline std::string render(std::string_view query,unsigned limit,const std::vector<Row>& rows,bool more,bool later,std::string_view error={},const Filters& filters={}){
 std::string out=R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta name="referrer" content="no-referrer"><title>Bitmagnet | Search</title><style>
:root{color-scheme:light dark;--bg:#f4f6f9;--panel:#fff;--ink:#17243a;--sub:#54657b;--line:#dce4ed;--accent:#245bd1;--on:#fff}
@media(prefers-color-scheme:dark){:root{--bg:#111827;--panel:#172233;--ink:#eef3fb;--sub:#a9b9ce;--line:#33445b;--accent:#91b6ff;--on:#111827}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.5 system-ui,sans-serif}
header{border-bottom:1px solid var(--line);background:var(--panel)}.wrap{max-width:1120px;margin:auto;padding:20px}
header .wrap{display:flex;align-items:center;justify-content:space-between;gap:12px}h1{font-size:1.45rem;margin:0}header span,p.small,small{color:var(--sub);font-size:.875rem}
main{min-height:70vh}h2{font-size:1.2rem}form{display:flex;flex-wrap:wrap;gap:10px;align-items:end}label{display:flex;flex-direction:column;gap:4px;font-weight:600}
label.query{flex:1;min-width:200px}input,select,button,.button{font:inherit;padding:10px 12px;border:1px solid var(--line);border-radius:8px;background:var(--panel);color:var(--ink)}
button,.button{background:var(--accent);color:var(--on);border:0;font-weight:600;cursor:pointer;text-decoration:none;display:inline-block}
a{color:var(--accent)}a:focus-visible,button:focus-visible,input:focus-visible,select:focus-visible{outline:3px solid var(--accent);outline-offset:3px}
.results{border:1px solid var(--line);border-radius:12px;background:var(--panel);overflow:hidden}.row{display:grid;grid-template-columns:minmax(0,1fr) 8rem;gap:12px;padding:14px 16px;border-bottom:1px solid var(--line)}
.row:last-child{border:0}.row strong{overflow-wrap:anywhere;display:block}.row code{overflow-wrap:anywhere;color:var(--sub);font-size:.78rem}.size{text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap}
nav{display:flex;flex-wrap:wrap;gap:12px;margin:18px 0}.notice{padding:16px;border:1px solid var(--line);border-radius:8px;background:var(--panel)}footer{color:var(--sub);font-size:.8rem;border-top:1px solid var(--line)}
@media(max-width:500px){.wrap{padding:14px}.row{grid-template-columns:1fr;gap:4px}.size{text-align:left}}
</style></head><body><header><div class="wrap"><h1>Bitmagnet</h1><span><a href="/admin">Administration</a></span></div></header><main class="wrap"><h2>Search torrent metadata</h2><form action="/ui" method="get" role="search"><label class="query">Search title<input name="q" type="search" maxlength="256" placeholder="Search indexed titles" value=")HTML";
 out+=escape(query);out+=R"HTML("></label><label>Results per page<select name="limit">)HTML";
 for(unsigned n:{25u,50u,100u})out+="<option value=\""+std::to_string(n)+"\""+(n==limit?" selected":"")+">"+std::to_string(n)+"</option>";
 out+=R"HTML(</select></label><label>Minimum MiB<input name="min_mib" type="number" min="0" max="17592186044415" value=")HTML"+escape(filters.min_mib)+R"HTML("></label><label>Maximum MiB<input name="max_mib" type="number" min="0" max="17592186044415" value=")HTML"+escape(filters.max_mib)+R"HTML("></label><label>Files<select name="files">)HTML";
 for(const auto& item:std::vector<std::pair<std::string,std::string>>{{"","Any"},{"single","Single file"},{"multi","Multiple files"}})out+="<option value=\""+item.first+"\""+(item.first==filters.files?" selected":"")+">"+item.second+"</option>";
 out+=R"HTML(</select></label><label>Hash order<select name="order"><option value="asc")HTML"+std::string(filters.descending?"":" selected")+R"HTML(>Ascending</option><option value="desc")HTML"+std::string(filters.descending?" selected":"")+R"HTML(>Descending</option></select></label><button type="submit">Search</button></form>)HTML";
 if(!error.empty())out+="<p class=\"notice\" role=\"alert\">"+escape(error)+"</p>";
 else{
  out+="<p class=\"small\" aria-live=\"polite\">"+std::to_string(rows.size())+" results on this page"+(more?" · more available":"")+". Ordered by infohash.</p>";
  if(rows.empty())out+="<p class=\"notice\">No matching records on this page.</p>";
  else{
   out+="<section class=\"results\" aria-label=\"Search results\">";
   for(const auto& row:rows){
    if(!hash_valid(row.hash))continue;
    out+="<article class=\"row\"><div><strong><a href=\"/ui/detail?hash="+row.hash+"\">"+escape(row.name)+"</a></strong><code>"+escape(row.hash)+"</code></div><div class=\"size\">"+size_label(row.size)+"</div></article>";
   }
   out+="</section>";
  }
 }
 if(later||more){
  auto first="/ui?q="+url_encode(query)+"&amp;limit="+std::to_string(limit)+"&amp;min_mib="+url_encode(filters.min_mib)+"&amp;max_mib="+url_encode(filters.max_mib)+"&amp;files="+url_encode(filters.files)+"&amp;order="+(filters.descending?"desc":"asc");
  out+="<nav aria-label=\"Pagination\">";
  if(later)out+="<a class=\"button\" href=\""+first+"\">First page</a>";
  if(more&&!rows.empty()&&hash_valid(rows.back().hash))out+="<a class=\"button\" rel=\"next\" href=\""+first+"&amp;after="+rows.back().hash+"\">Next page</a>";
  out+="</nav>";
 }
 out+="</main><footer><div class=\"wrap\">Read-only metadata index · Server-rendered HTML · No JavaScript required</div></footer></body></html>";
 return out;
}
}
