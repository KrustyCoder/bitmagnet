#pragma once
#include "webui.hpp"
#include <utility>
namespace webui {
struct FileRow { std::vector<std::string> components; uint64_t size; };
struct Detail { Row row; uint64_t total=0; std::vector<FileRow> files; bool layout_available=false; };
struct Media { std::string kind,title,date,overview,poster;uint64_t id=0; };
inline bool poster_valid(std::string_view s){
 if(s.size()<6||s.size()>128||s.front()!='/'||s.substr(s.size()-4)!=".jpg"||s.find("..")!=std::string_view::npos)return false;
 for(char c:s.substr(1))if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'))return false;
 return true;
}
inline std::string page(std::string_view title,std::string_view body){
 return R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><meta name="referrer" content="no-referrer"><title>)HTML"+escape(title)+R"HTML( | Bitmagnet</title><style>
 :root{color-scheme:light dark;--bg:#f4f6f9;--panel:#fff;--fg:#17243a;--line:#dce4ed;--accent:#245bd1}
 @media(prefers-color-scheme:dark){:root{--bg:#111827;--panel:#172233;--fg:#eef3fb;--line:#33445b;--accent:#91b6ff}}
 *{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.5 system-ui,sans-serif}
 main,header{max-width:1120px;margin:auto;padding:20px}a{color:var(--accent)}header{display:flex;gap:20px;align-items:center}h1{font-size:1.55rem;overflow-wrap:anywhere}h2{font-size:1.15rem}
 section,aside{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:16px;margin:12px 0}dl{display:grid;grid-template-columns:1fr 1fr;gap:8px}dt,dd{margin:0;overflow-wrap:anywhere}
 ul{list-style:none;padding:0;margin:0}li{display:flex;justify-content:space-between;gap:16px;border-bottom:1px solid var(--line);padding:10px 0}li span,code{overflow-wrap:anywhere}li small{white-space:nowrap}nav{display:flex;gap:16px;flex-wrap:wrap;margin-top:16px}
 label{display:block;margin:10px 0}input,select,button{font:inherit;padding:8px;border:1px solid var(--line);border-radius:6px;max-width:100%}button{cursor:pointer}img{max-width:180px;height:auto;float:left;margin:0 16px 12px 0}section.media{display:flow-root}
 @media(max-width:500px){main,header{padding:12px}li{flex-direction:column;gap:4px}dl{grid-template-columns:1fr}dd{margin-bottom:8px}}
 </style></head><body><header><strong>Bitmagnet</strong><a href="/ui">Search</a><a href="/admin">Administration</a></header><main><h1>)HTML"+escape(title)+"</h1>"+std::string(body)+"</main></body></html>";
}
inline std::string detail(const Detail& d,const Media* media,bool posters,uint64_t offset,std::string_view media_note={}){
 std::string body="<section><dl><dt>Infohash</dt><dd><code>"+escape(d.row.hash)+"</code></dd><dt>Total size</dt><dd>"+size_label(d.row.size)+"</dd></dl></section>";
 if(media){
  body+="<section class=\"media\"><h2>TMDB details</h2>";
  if(posters&&poster_valid(media->poster))body+="<img loading=\"lazy\" width=\"180\" src=\"https://image.tmdb.org/t/p/w342"+escape(media->poster)+"\" alt=\"Poster\">";
  body+="<h3>"+escape(media->title)+"</h3><p>"+escape(media->kind)+" · "+escape(media->date)+"</p><p>"+escape(media->overview)+"</p><p><a rel=\"noreferrer\" href=\"https://www.themoviedb.org/"+escape(media->kind)+"/"+std::to_string(media->id)+"\">View on TMDB</a></p><p><small>This product uses the TMDB API but is not endorsed or certified by TMDB.</small></p></section>";
 }else if(!media_note.empty())body+="<section><h2>TMDB details</h2><p>"+escape(media_note)+"</p></section>";
 body+="<section><h2>Files and directories</h2>";
 if(!d.layout_available)body+="<p>File layouts are unavailable in the legacy index.</p>";
 else{
  body+="<p>"+std::to_string(d.total)+" files · showing "+std::to_string(d.files.size())+"</p><ul>";
  uint64_t file_index=offset;for(const auto& f:d.files){body+="<li><span>";bool first=true;for(const auto& c:f.components){if(!first)body+=" / ";first=false;body+=escape(c);}body+="<br><a href=\"/ui/matches?hash="+d.row.hash+"&amp;file="+std::to_string(file_index++)+"\">Find other torrents with this file</a></span><small>"+size_label(f.size)+"</small></li>";}
  body+="</ul><nav aria-label=\"File pages\">";
  if(offset)body+="<a href=\"/ui/detail?hash="+d.row.hash+"&amp;offset="+std::to_string(offset>=50?offset-50:0)+"\">Previous files</a>";
  if(offset+d.files.size()<d.total)body+="<a href=\"/ui/detail?hash="+d.row.hash+"&amp;offset="+std::to_string(offset+d.files.size())+"\">Next files</a>";
  body+="</nav>";
 }
 body+="</section>";return page(d.row.name,body);
}
struct MatchRow{std::string hash;uint64_t ordinal,size;bool strong;};
inline std::string matches(const std::string& hash,uint64_t ordinal,const std::vector<MatchRow>& rows){
 std::string body="<section><p>Source <code>"+escape(hash)+"</code>, file "+std::to_string(ordinal+1)+".</p><p>Matching isolated v1 piece hashes are strong evidence; name and size alone are only a candidate. Always force a local torrent-client recheck. Do not mark files complete or start seeding unverified data. Files spanning shared pieces may need neighboring bytes.</p><p><a href=\"/ui/detail?hash="+hash+"&amp;offset="+std::to_string(ordinal/50*50)+"\">Back to source files</a></p></section><section><h2>Other indexed torrents</h2>";
 if(rows.empty())body+="<p>No indexed candidates found. Older metadata may need replay/backfill; absence is not proof of no match.</p>";
 else{body+="<ul>";for(const auto& r:rows){if(!hash_valid(r.hash))continue;body+="<li><span><a href=\"/ui/detail?hash="+r.hash+"&amp;offset="+std::to_string(r.ordinal/50*50)+"\"><code>"+r.hash+"</code></a><br>File "+std::to_string(r.ordinal+1)+" · "+(r.strong?"Matching isolated v1 piece hashes":"Name and size candidate")+"</span><small>"+size_label(r.size)+"</small></li>";}body+="</ul><p>Up to 200 candidate file entries. Multiple files can belong to the same torrent.</p>";}
 body+="</section>";return page("Cross-torrent file matches",body);
}
inline std::string dashboard(const std::vector<std::pair<std::string,std::string>>& values,bool can_link,std::string_view csrf,std::string_view notice={}){
 std::string body;if(!notice.empty())body+="<aside role=\"status\">"+escape(notice)+"</aside>";
 body+="<section><h2>Service and storage overview</h2><dl>";
 for(const auto& [key,value]:values)body+="<dt>"+escape(key)+"</dt><dd>"+escape(value)+"</dd>";
 body+="</dl><p>Counts from active ClickHouse parts are physical estimates, not exact logical counts. Process counters reset on restart. Historical data is available in VictoriaMetrics and VictoriaLogs.</p></section>";
 if(can_link)body+="<section><h2>Link movie or TV metadata</h2><p>Enter a verified TMDB ID and torrent infohash. Only the media ID is sent to TMDB. This replaces any previous manual association.</p><form method=\"post\" action=\"/admin/tmdb\"><input type=\"hidden\" name=\"csrf\" value=\""+escape(csrf)+"\"><label>Infohash <input name=\"hash\" required minlength=\"40\" maxlength=\"40\" pattern=\"[0-9a-f]{40}\"></label><label>Media type <select name=\"kind\"><option value=\"movie\">Movie</option><option value=\"tv\">TV</option></select></label><label>TMDB ID <input name=\"id\" type=\"number\" min=\"1\" max=\"4294967295\" required></label><button type=\"submit\">Fetch and link</button></form></section>";
 else body+="<section><h2>TMDB</h2><p>Configure TMDB_READ_TOKEN and the media table to enable manual linking.</p></section>";
 body+="<section><h2>About</h2><p>This product uses the TMDB API but is not endorsed or certified by TMDB. <a href=\"https://www.themoviedb.org\" rel=\"noreferrer\">The Movie Database</a></p></section>";
 return page("Administration",body);
}
}
