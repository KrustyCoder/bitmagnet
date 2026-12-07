package main

import (
 "bytes"
 "context"
 "crypto/sha1"
 "encoding/hex"
 "encoding/json"
 "errors"
 "net/http"
 "net/http/httptest"
 "testing"
)

func fixture() incoming {
 raw:=[]byte("d4:name7:fixturee")
 h:=sha1.Sum(raw)
 return incoming{Infohash:hex.EncodeToString(h[:]),RawHex:hex.EncodeToString(raw),NameHex:hex.EncodeToString([]byte("fixture")),Size:1}
}
func payload(records ...incoming)[]byte { b,_:=json.Marshal(batch{1,records});return b }
func TestParseAndDedup(t *testing.T){
 f:=fixture()
 rs,err:=parseBatch(bytes.NewReader(payload(f,f)))
 if err!=nil||len(rs)!=1||len(rs[0].RawSHA)!=64 {t.Fatalf("invalid result %v %v",rs,err)}
 f.RawHex="6465"
 if _,err=parseBatch(bytes.NewReader(payload(f)));err==nil{t.Fatal("accepted incorrect infohash")}
 f=fixture();f.NameHex="zz"
 if _,err=parseBatch(bytes.NewReader(payload(f)));err==nil{t.Fatal("accepted invalid hex")}
 f=fixture();other:=f;other.Size=2
 if _,err=parseBatch(bytes.NewReader(payload(f,other)));err==nil{t.Fatal("accepted conflicting duplicate")}
}
type fakeObjects struct{puts int; fail bool}
func (f *fakeObjects) Put(_ context.Context,_ record)error{f.puts++;if f.fail{return errors.New("s3 failed")};return nil}
type fakeIndex struct{ rows map[string]string; inserts int; fail bool }
func (f *fakeIndex) Existing(_ context.Context,_ []record)(map[string]string,error){return f.rows,nil}
func (f *fakeIndex) Insert(_ context.Context,rows []row)error{if f.fail{return errors.New("index failed")};f.inserts++;for _,r:=range rows{f.rows[r.Infohash]=r.RawSHA};return nil}
func (f *fakeIndex) Search(context.Context,string,string,int)([]byte,error){return nil,nil}
func (f *fakeIndex) Ping(context.Context)error{return nil}
func TestReplayAndFailure(t *testing.T){
 o:=&fakeObjects{}
 i:=&fakeIndex{rows:map[string]string{}}
 b:=&backend{objects:o,index:i,token:"test"}
 send:=func(auth bool)int{
  req:=httptest.NewRequest(http.MethodPost,"/v1/metadata/batch",bytes.NewReader(payload(fixture())))
  if auth{req.Header.Set("Authorization","Bearer test")}
  w:=httptest.NewRecorder();b.routes().ServeHTTP(w,req);return w.Code
 }
 if send(false)!=401{t.Fatal("unauthenticated write")}
 o.fail=true
 if send(true)!=503||i.inserts!=0{t.Fatal("indexed before object stored")}
 o.fail=false;i.fail=true
 if send(true)!=503||len(i.rows)!=0{t.Fatal("acknowledged failed index insert")}
 i.fail=false
 if send(true)!=200||i.inserts!=1{t.Fatal("first insert failed")}
 before:=o.puts
 if send(true)!=200||i.inserts!=1||o.puts!=before{t.Fatal("replay rewrote data")}
 i.rows[fixture().Infohash]="conflict"
 if send(true)!=409{t.Fatal("collision not rejected")}
}
