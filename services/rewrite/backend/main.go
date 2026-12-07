package main

import (
 "bytes"
 "context"
 "crypto/sha1"
 "crypto/sha256"
 "crypto/subtle"
 "encoding/hex"
 "encoding/json"
 "errors"
 "fmt"
 "io"
 "log"
 "net/http"
 "net/url"
 "os"
 "strconv"
 "strings"
 "sync"
 "sync/atomic"
 "time"

 "github.com/klauspost/compress/zstd"
 "github.com/minio/minio-go/v7"
 "github.com/minio/minio-go/v7/pkg/credentials"
)

const maxBody = 16 << 20
const maxRaw = 2 << 20
const maxRecords = 128

type incoming struct {
 Infohash string `json:"infohash"`
 RawHex string `json:"raw_hex"`
 NameHex string `json:"name_hex"`
 Size uint64 `json:"size_bytes"`
}
type batch struct {
 Version int `json:"version"`
 Records []incoming `json:"records"`
}
type row struct {
 Infohash string `json:"infohash"`
 RawSHA string `json:"raw_sha256"`
 Name string `json:"name"`
 Size uint64 `json:"size_bytes"`
 ObjectKey string `json:"object_key"`
 RawSize int `json:"raw_size"`
}
type record struct { row; Raw []byte }

func validHex(s string, n int) bool {
 if len(s)!=2*n || s!=strings.ToLower(s) { return false }
 _, err:=hex.DecodeString(s)
 return err==nil
}
func parseBatch(r io.Reader) ([]record,error) {
 d:=json.NewDecoder(r)
 d.DisallowUnknownFields()
 var b batch
 if err:=d.Decode(&b);err!=nil { return nil,err }
 if err:=d.Decode(new(any));err!=io.EOF { return nil,errors.New("trailing data") }
 if b.Version!=1 || len(b.Records)==0 || len(b.Records)>maxRecords { return nil,errors.New("unsupported version or batch size") }
 out:=make([]record,0,len(b.Records))
 seen:=make(map[string]row)
 for _, item:=range b.Records {
  if !validHex(item.Infohash,20) || len(item.RawHex)==0 || len(item.RawHex)>2*maxRaw || len(item.NameHex)>8192 { return nil,errors.New("invalid hash or record size") }
  data,err:=hex.DecodeString(item.RawHex)
  if err!=nil || len(data)<2 || data[0]!='d' || data[len(data)-1]!='e' { return nil,errors.New("expected raw info dictionary") }
  h:=sha1.Sum(data)
  if hex.EncodeToString(h[:])!=item.Infohash { return nil,errors.New("infohash mismatch") }
  name,err:=hex.DecodeString(item.NameHex)
  if err!=nil || len(name)==0 { return nil,errors.New("invalid name") }
  digest:=sha256.Sum256(data)
  rawHash:=hex.EncodeToString(digest[:])
  v:=row{Infohash:item.Infohash,RawSHA:rawHash,Name:strings.ToValidUTF8(string(name),"\uFFFD"),Size:item.Size,
   ObjectKey:"metadata/raw-v1/"+rawHash[:2]+"/"+rawHash[2:4]+"/"+rawHash+".bencode.zst",RawSize:len(data)}
  if old,ok:=seen[v.Infohash];ok {
   if old!=v { return nil,errors.New("conflicting duplicate within batch") }
   continue
  }
  seen[v.Infohash]=v
  out=append(out,record{v,data})
 }
 return out,nil
}

type objectStore interface { Put(context.Context,record) error }
type indexStore interface {
 Existing(context.Context,[]record)(map[string]string,error)
 Insert(context.Context,[]row) error
 Search(context.Context,string,string,int)([]byte,error)
 Ping(context.Context) error
}

type backend struct {
 objects objectStore
 index indexStore
 token string
 // One writer per instance. Deploy exactly ONE instance until distributed
 // ingestion coordination and conflict detection are implemented.
 mu sync.Mutex
 accepted, duplicates, failures atomic.Uint64
}
func (b *backend) authorized(r *http.Request) bool {
 return subtle.ConstantTimeCompare([]byte(r.Header.Get("Authorization")),[]byte("Bearer "+b.token))==1
}
func (b *backend) ingest(w http.ResponseWriter,r *http.Request) {
 if !b.authorized(r) {http.Error(w,"unauthorized",401);return}
 records,err:=parseBatch(http.MaxBytesReader(w,r.Body,maxBody))
 if err!=nil {b.failures.Add(1);http.Error(w,"invalid batch",400);return}
 ctx,cancel:=context.WithTimeout(r.Context(),90*time.Second);defer cancel()
 b.mu.Lock();defer b.mu.Unlock()
 existing,err:=b.index.Existing(ctx,records)
 if err!=nil {b.fail(w,err);return}
 // Validate every conflict before performing any mutation.
 for _,rec:=range records {
  if digest,ok:=existing[rec.Infohash];ok && digest!=rec.RawSHA {
   b.failures.Add(1);http.Error(w,"infohash collision or conflicting raw metadata",409);return
  }
 }
 rows:=make([]row,0,len(records))
 for _,rec:=range records {
  if _,ok:=existing[rec.Infohash];ok {continue}
  if err=b.objects.Put(ctx,rec);err!=nil {b.fail(w,err);return}
  rows=append(rows,rec.row)
 }
 if len(rows)>0 {
  if err=b.index.Insert(ctx,rows);err!=nil {b.fail(w,err);return}
 }
 b.accepted.Add(uint64(len(rows)))
 b.duplicates.Add(uint64(len(records)-len(rows)))
 w.Header().Set("Content-Type","application/json")
 _=json.NewEncoder(w).Encode(map[string]int{"inserted":len(rows),"already_present":len(records)-len(rows)})
}
func (b *backend) fail(w http.ResponseWriter,err error) {
 b.failures.Add(1)
 log.Printf("ingest dependency failure: %T",err)
 http.Error(w,"dependency failure; retry identical batch",503)
}
func (b *backend) search(w http.ResponseWriter,r *http.Request) {
 if !b.authorized(r) {http.Error(w,"unauthorized",401);return}
 q,after:=r.URL.Query().Get("q"),r.URL.Query().Get("after")
 limit:=100
 if n:=r.URL.Query().Get("limit");n!="" {var err error;limit,err=strconv.Atoi(n);if err!=nil {http.Error(w,"invalid limit",400);return}}
 if limit<1||limit>200||len(q)>256||(after!=""&&!validHex(after,20)) {http.Error(w,"invalid query",400);return}
 data,err:=b.index.Search(r.Context(),q,after,limit)
 if err!=nil {http.Error(w,"query failed",503);return}
 w.Header().Set("Content-Type","application/x-ndjson")
 _,_=w.Write(data)
}
func (b *backend) routes() http.Handler {
 m:=http.NewServeMux()
 m.HandleFunc("POST /v1/metadata/batch",b.ingest)
 m.HandleFunc("GET /v1/torrents",b.search)
 m.HandleFunc("GET /healthz",func(w http.ResponseWriter,r *http.Request){
  if err:=b.index.Ping(r.Context());err!=nil {http.Error(w,"not ready",503);return}
  _,_=io.WriteString(w,"ok\n")
 })
 m.HandleFunc("GET /metrics",func(w http.ResponseWriter,r *http.Request){
  if !b.authorized(r){http.Error(w,"unauthorized",401);return}
  w.Header().Set("Content-Type","text/plain; version=0.0.4")
  fmt.Fprintf(w,"bitmagnet_rewrite_inserted_total %d\nbitmagnet_rewrite_replayed_total %d\nbitmagnet_rewrite_failed_batches_total %d\n",b.accepted.Load(),b.duplicates.Load(),b.failures.Load())
 })
 return m
}

type clickhouse struct { endpoint,user,password string; client *http.Client }
func (c *clickhouse) request(ctx context.Context,query string,params url.Values,body io.Reader)([]byte,error) {
 u,err:=url.Parse(c.endpoint);if err!=nil{return nil,err}
 v:=u.Query()
 v.Set("database","bitmagnet_rewrite")
 v.Set("query",query)
 v.Set("wait_end_of_query","1")
 for k,values:=range params {for _,value:=range values {v.Add(k,value)}}
 u.RawQuery=v.Encode()
 req,err:=http.NewRequestWithContext(ctx,http.MethodPost,u.String(),body);if err!=nil{return nil,err}
 req.SetBasicAuth(c.user,c.password)
 req.Header.Set("Content-Type","text/plain")
 resp,err:=c.client.Do(req);if err!=nil{return nil,err};defer resp.Body.Close()
 data,err:=io.ReadAll(io.LimitReader(resp.Body,(8<<20)+1))
 if err!=nil{return nil,err}
 if len(data)>8<<20||resp.StatusCode!=200||resp.Header.Get("X-ClickHouse-Exception-Code")!="" {return nil,fmt.Errorf("ClickHouse request failed, status %d",resp.StatusCode)}
 return data,nil
}
func (c *clickhouse) Ping(ctx context.Context)error {
 _,err:=c.request(ctx,"SELECT 1 FROM torrents LIMIT 0",nil,nil);return err
}
func (c *clickhouse) Existing(ctx context.Context,records []record)(map[string]string,error) {
 keys:=make([]string,0,len(records))
 for _,r:=range records {if !validHex(r.Infohash,20){return nil,errors.New("invalid key")};keys=append(keys,"'"+r.Infohash+"'")}
 // Validated lowercase hex only; no arbitrary user strings enter SQL.
 data,err:=c.request(ctx,"SELECT infohash, raw_sha256 FROM torrents FINAL WHERE infohash IN ("+strings.Join(keys,",")+") FORMAT JSONEachRow",nil,nil)
 if err!=nil{return nil,err}
 result:=map[string]string{}
 dec:=json.NewDecoder(bytes.NewReader(data))
 for {var r row;err=dec.Decode(&r);if err==io.EOF{break};if err!=nil{return nil,err};if !validHex(r.Infohash,20)||!validHex(r.RawSHA,32){return nil,errors.New("invalid index response")};result[r.Infohash]=r.RawSHA}
 return result,nil
}
func (c *clickhouse) Insert(ctx context.Context,rows []row)error {
 var body bytes.Buffer
 enc:=json.NewEncoder(&body)
 for _,r:=range rows {if err:=enc.Encode(r);err!=nil{return err}}
 data,err:=c.request(ctx,"INSERT INTO torrents FORMAT JSONEachRow",nil,&body)
 if err!=nil{return err}
 if len(bytes.TrimSpace(data))!=0{return errors.New("unexpected insert response")}
 return nil
}
func (c *clickhouse) Search(ctx context.Context,q,after string,limit int)([]byte,error) {
 return c.request(ctx,"SELECT infohash, name, size_bytes, raw_sha256 FROM torrents FINAL WHERE infohash > {after:String} AND positionCaseInsensitiveUTF8(name,{q:String}) > 0 ORDER BY infohash LIMIT {limit:UInt32} FORMAT JSONEachRow",
 url.Values{"param_after":{after},"param_q":{q},"param_limit":{strconv.Itoa(limit)}},nil)
}

type s3Objects struct { client *minio.Client; bucket string; encoder *zstd.Encoder }
func (s *s3Objects) Put(ctx context.Context,r record)error {
 stat,err:=s.client.StatObject(ctx,s.bucket,r.ObjectKey,minio.StatObjectOptions{})
 if err==nil {
  // Fast replay check; full decompression/checksum audit is still required.
  for k,v:=range stat.UserMetadata {if strings.EqualFold(k,"raw-sha256")&&v==r.RawSHA{return nil}}
  return errors.New("existing object checksum metadata missing or different")
 }
 code:=minio.ToErrorResponse(err).Code
 if code!="NoSuchKey"&&code!="NotFound"&&code!="NoSuchObject"{return err}
 compressed:=s.encoder.EncodeAll(r.Raw,nil)
 _,err=s.client.PutObject(ctx,s.bucket,r.ObjectKey,bytes.NewReader(compressed),int64(len(compressed)),minio.PutObjectOptions{
  ContentType:"application/zstd",UserMetadata:map[string]string{"raw-sha256":r.RawSHA,"raw-size":strconv.Itoa(len(r.Raw))}})
 return err
}
func required(name string)string{v:=os.Getenv(name);if v==""{log.Fatalf("missing %s",name)};return v}
func main(){
 token:=required("INGEST_TOKEN");if len(token)<32{log.Fatal("INGEST_TOKEN must have at least 32 characters")}
 ch:=&clickhouse{required("CLICKHOUSE_URL"),required("CLICKHOUSE_USER"),required("CLICKHOUSE_PASSWORD"),&http.Client{Timeout:45*time.Second}}
 s3,err:=minio.New(required("S3_ENDPOINT"),&minio.Options{Creds:credentials.NewStaticV4(required("S3_ACCESS_KEY"),required("S3_SECRET_KEY"),""),Secure:os.Getenv("S3_TLS")!="false"})
 if err!=nil{log.Fatal(err)}
 bucket:=required("S3_BUCKET")
 ctx,cancel:=context.WithTimeout(context.Background(),30*time.Second)
 exists,err:=s3.BucketExists(ctx,bucket)
 if err==nil&&!exists&&os.Getenv("S3_CREATE_BUCKET")=="true"{err=s3.MakeBucket(ctx,bucket,minio.MakeBucketOptions{});exists=err==nil}
 cancel()
 if err!=nil||!exists{log.Fatal("object bucket unavailable; provision before startup")}
 enc,err:=zstd.NewWriter(nil,zstd.WithEncoderConcurrency(1));if err!=nil{log.Fatal(err)};defer enc.Close()
 b:=&backend{objects:&s3Objects{s3,bucket,enc},index:ch,token:token}
 server:=&http.Server{Addr:":8080",Handler:b.routes(),ReadHeaderTimeout:5*time.Second,ReadTimeout:30*time.Second,WriteTimeout:120*time.Second,IdleTimeout:30*time.Second,MaxHeaderBytes:8192}
 log.Print("experimental metadata backend listening on :8080")
 log.Fatal(server.ListenAndServe())
}
