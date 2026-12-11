#include "https.h"
#include <stdio.h>
#include <string.h>
namespace fake {
const char* response="";size_t position=0;char request[20000]={};size_t sent=0;
uint32_t clock=0;bool holdOpen=false,trusted=false,connectionOk=true,writeOk=true;
}
static int failures=0,checks=0;
#define CHECK(x) do {++checks;if(!(x)){++failures;printf("FAIL line %d: %s\n",__LINE__,#x);}}while(0)
static void respond(const char* text) {
  fake::response=text;fake::clock=0;fake::holdOpen=false;fake::trusted=false;fake::connectionOk=fake::writeOk=true;
}
int main() {
  Https http;
  respond("HTTP/1.1 200 OK\r\nContent-Length: 8\r\nETag: \"abc123\"\r\n\r\n\"TEST:1\"");
  CHECK(http.request("example.test","GET","/command.json",nullptr,"application/json",nullptr,true)==200);
  CHECK(!strcmp(http.body,"\"TEST:1\"")&&!strcmp(http.etag,"\"abc123\""));
  CHECK(fake::trusted&&strstr(fake::request,"X-Firebase-ETag: true\r\n"));
  respond("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\n{\"a\r\n4\r\n\":1}\r\n0\r\n\r\n");
  CHECK(http.request("example.test","GET","/")==200&&!strcmp(http.body,"{\"a\":1}"));
  respond("HTTP/1.1 204 No Content\r\n\r\n");
  CHECK(http.request("example.test","PUT","/telemetry.json","{}", "application/json","\"abc123\"")==204);
  CHECK(strstr(fake::request,"If-Match: \"abc123\"\r\n")&&strstr(fake::request,"Content-Length: 2\r\n"));
  respond("HTTP/1.1 412 Precondition Failed\r\nContent-Length: 4\r\n\r\nnull");
  CHECK(http.request("example.test","PUT","/command.json","\"\"")==412);
  respond("HTTP/1.1 200 OK\r\nContent-Length: 999999\r\n\r\n{}");
  CHECK(http.request("example.test","GET","/")==-4);
  respond("HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\n\"TEST");
  CHECK(http.request("example.test","GET","/")==-3);
  respond("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZ\r\nx\r\n");
  CHECK(http.request("example.test","GET","/")==-4);
  respond("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nxNOTCRLF");
  CHECK(http.request("example.test","GET","/")==-3);
  respond("HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\n\r\nblah");
  CHECK(http.request("example.test","GET","/")==-4);
  respond("HTTP/1.1 200 OK\r\n\r\n{\"a\":1}");
  CHECK(http.request("example.test","GET","/")==200&&!strcmp(http.body,"{\"a\":1}"));
  respond("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\na");fake::holdOpen=true;
  CHECK(http.request("example.test","GET","/")==-3&&fake::clock>=config::HTTP_TIMEOUT_MS);
  respond("");fake::connectionOk=false;CHECK(http.request("example.test","GET","/")==-1);
  respond("");fake::writeOk=false;CHECK(http.request("example.test","GET","/")==-2);
  // Keep-Alive reuses open connection on same host without extra TLS connect.
  fake::connects=0;
  respond("HTTP/1.1 204 No Content\r\n\r\n");fake::holdOpen=true;
  CHECK(http.request("db.example","PUT","/t.json","{}","application/json",nullptr,false,true)==204);
  CHECK(fake::connects==1 && strstr(fake::request,"Connection: keep-alive\r\n")!=nullptr);
  fake::response="HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n\"\"";fake::position=0;fake::sent=0;fake::request[0]=0;
  CHECK(http.request("db.example","GET","/c.json",nullptr,"application/json",nullptr,false,true)==200);
  CHECK(fake::connects==1 && !strcmp(http.body,"\"\""));
  http.close();
  printf("%d HTTP checks, %d failures\n",checks,failures);return failures?1:0;
}
