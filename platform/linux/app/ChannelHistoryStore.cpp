#include "ChannelHistoryStore.h"
#include "SHA256.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <limits>
#include <iterator>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace meshcore_linux {
namespace {
constexpr std::array<uint8_t, 4> kLegacyMagic{{'M', 'C', 'H', '2'}};
constexpr std::array<uint8_t, 4> kMagic{{'M', 'C', 'H', '3'}};
void put8(std::vector<uint8_t>& out, uint8_t v) { out.push_back(v); }
void put16(std::vector<uint8_t>& out, uint16_t v) { out.push_back(v); out.push_back(v >> 8); }
void put32(std::vector<uint8_t>& out, uint32_t v) { for (int i=0;i<4;++i) out.push_back(v >> (8*i)); }
void put64(std::vector<uint8_t>& out, uint64_t v) { for (int i=0;i<8;++i) out.push_back(v >> (8*i)); }
uint16_t get16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16) | (uint32_t(p[3])<<24); }
uint64_t get64(const uint8_t* p) { uint64_t v=0; for(int i=0;i<8;++i) v |= uint64_t(p[i]) << (8*i); return v; }
uint32_t crc32(const uint8_t* d, size_t n) { uint32_t c=0xffffffffu; for(size_t i=0;i<n;++i){c^=d[i];for(int b=0;b<8;++b)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return ~c; }
std::string keyHex(const std::vector<uint8_t>& key) { static constexpr char h[]="0123456789abcdef"; std::string s; s.reserve(key.size()*2); for(auto b:key){s+=h[b>>4];s+=h[b&15];}return s; }
bool writeAll(int fd,const uint8_t* p,size_t n){size_t o=0;while(o<n){ssize_t w=::write(fd,p+o,n-o);if(w>0)o+=size_t(w);else if(w<0&&errno==EINTR)continue;else return false;}return true;}
bool readAll(int fd,std::vector<uint8_t>& b){std::array<uint8_t,8192> x{};for(;;){ssize_t n=::read(fd,x.data(),x.size());if(n>0)b.insert(b.end(),x.begin(),x.begin()+n);else if(n==0)return true;else if(errno!=EINTR)return false;}}
bool readAt(int fd,uint64_t offset,uint8_t* data,size_t size){size_t done=0;while(done<size){ssize_t n=::pread(fd,data+done,size-done,static_cast<off_t>(offset+done));if(n>0)done+=static_cast<size_t>(n);else if(n<0&&errno==EINTR)continue;else return false;}return true;}
bool writeAt(int fd,uint64_t offset,const uint8_t* data,size_t size){size_t done=0;while(done<size){ssize_t n=::pwrite(fd,data+done,size-done,static_cast<off_t>(offset+done));if(n>0)done+=static_cast<size_t>(n);else if(n<0&&errno==EINTR)continue;else return false;}return true;}
bool take(size_t& i,size_t end,size_t n){if(n>end-i)return false;i+=n;return true;}
std::string recordKey(const StoredUiMessage& m){std::ostringstream s;s<<m.timestamp<<'|'<<m.outgoing<<'|'<<m.text.size()<<':'<<m.text;return s.str();}
bool writeSnapshot(const std::string& path,const std::vector<uint8_t>& bytes,std::string& error){
  std::filesystem::path target(path);std::error_code ec;std::filesystem::create_directories(target.parent_path(),ec);
  if(ec||::chmod(target.parent_path().c_str(),0700)!=0){error="cannot create private history directory: "+(ec?ec.message():std::string(std::strerror(errno)));return false;}
  std::string t=path+".tmp.XXXXXX";std::vector<char> tmp(t.begin(),t.end());tmp.push_back('\0');int fd=::mkstemp(tmp.data());
  if(fd<0){error="cannot create history file: "+std::string(std::strerror(errno));return false;}::fcntl(fd,F_SETFD,FD_CLOEXEC);::fchmod(fd,0600);
  bool ok=writeAll(fd,bytes.data(),bytes.size())&&::fsync(fd)==0;int e=errno;::close(fd);t=tmp.data();
  if(!ok||::rename(t.c_str(),path.c_str())!=0){int re=errno;::unlink(t.c_str());error="cannot commit history file: "+std::string(std::strerror(ok?re:e));return false;}
  int d=::open(target.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(d<0){error="cannot open history directory for sync";return false;}ok=::fsync(d)==0;::close(d);if(!ok){error="cannot sync history directory";return false;}return true;
}
} // namespace

std::vector<uint8_t> channelSecretFingerprint(const uint8_t* data,size_t n){SHA256 h;std::array<uint8_t,SHA256::HASH_SIZE>d{};h.update(data,n);h.finalize(d.data(),d.size());return {d.begin(),d.end()};}
ChannelHistoryStore::ChannelHistoryStore(std::string d):directory_(std::move(d)){}
std::string ChannelHistoryStore::pathFor(const std::vector<uint8_t>& k,uint8_t slot,const std::string& name,const std::vector<uint8_t>& fp)const{
 if(k.size()!=32||fp.size()!=32)return {};return directory_+"/channel-history-v2-"+keyHex(k)+"-"+std::to_string(slot)+"-"+keyHex({name.begin(),name.end()})+"-"+keyHex(fp)+".bin";
}
std::string ChannelHistoryStore::defaultDirectory(){const char* s=getenv("XDG_STATE_HOME");if(s&&s[0]=='/')return std::string(s)+"/meshcore-cardputer";const char*h=getenv("HOME");if(h&&h[0]=='/')return std::string(h)+"/.local/state/meshcore-cardputer";return "/tmp/meshcore-cardputer-state-"+std::to_string((unsigned long)::getuid());}

bool ChannelHistoryStore::load(const std::vector<uint8_t>& key,uint8_t slot,const std::string& name,const std::vector<uint8_t>& fp,ChannelHistory& out,bool& matched,std::string& error)const{
 matched=false;out={};std::string path=pathFor(key,slot,name,fp);if(path.empty()){error="Companion public key is not verified";return false;}
 int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){if(errno==ENOENT)return true;error="cannot open history: "+std::string(std::strerror(errno));return false;}
 struct stat st{};std::vector<uint8_t>b;bool ok=::fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&readAll(fd,b);int saved=errno;::close(fd);if(!ok){error="history file is unreadable";errno=saved;return false;}
 if(b.size()<82){error="history file is truncated";return false;}
 bool legacy=std::equal(kLegacyMagic.begin(),kLegacyMagic.end(),b.begin());bool current=std::equal(kMagic.begin(),kMagic.end(),b.begin());if(!legacy&&!current){error="history file has an invalid header";return false;}
 if(legacy){
  if(b.size()<4+32+1+1+32+4+2+2+4||get32(b.data()+b.size()-4)!=crc32(b.data(),b.size()-4)){error="legacy history file is invalid";return false;}
  size_t i=4;std::vector<uint8_t> sk(b.begin()+i,b.begin()+i+32);i+=32;uint8_t si=b[i++],nl=b[i++];std::vector<uint8_t>sfp(b.begin()+i,b.begin()+i+32);i+=32;
  uint32_t unread=get32(b.data()+i);i+=4;uint16_t dl=get16(b.data()+i);i+=2;uint16_t count=get16(b.data()+i);i+=2;
  if(nl>32||i+nl+dl>b.size()-4){error="legacy history lengths are invalid";return false;}std::string sn((char*)&b[i],nl);i+=nl;ChannelHistory d;d.unread=unread;d.draft.assign((char*)&b[i],dl);i+=dl;
  for(uint32_t n=0;n<count;++n){if(i+8>b.size()-4){error="legacy history record is truncated";return false;}StoredUiMessage m;m.timestamp=get32(&b[i]);i+=4;uint8_t dir=b[i++],sl=b[i++];uint16_t tl=get16(&b[i]);i+=2;if(dir>1||sl>32||i+sl+tl>b.size()-4){error="legacy history record is invalid";return false;}m.outgoing=dir;m.state.assign((char*)&b[i],sl);i+=sl;m.text.assign((char*)&b[i],tl);i+=tl;d.messages.push_back(std::move(m));}
  if(i!=b.size()-4){error="legacy history has trailing data";return false;}if(sk==key&&si==slot&&sn==name&&sfp==fp){out=std::move(d);matched=true;}return true;
 }
 // MCH3 has no total record count. Length-delimited records continue to EOF,
 // so adding records does not require widening a count field or raising a cap.
 size_t i=4;
 if (b.size() < 4 + 32 + 1 + 1 + 32 + 8 + 8) { error = "history header is truncated"; return false; }
 std::vector<uint8_t> sk(b.begin() + i, b.begin() + i + 32); i += 32;
 const uint8_t si = b[i++];
 const uint8_t nl = b[i++];
 std::vector<uint8_t> sfp(b.begin() + i, b.begin() + i + 32); i += 32;
 if (i > b.size() || b.size() - i < 16) { error = "history header is truncated"; return false; }
 const uint64_t unread = get64(b.data() + i); i += 8;
 const uint64_t dl = get64(b.data() + i); i += 8;
 if (nl > 32 || i > b.size() || nl > b.size() - i || dl > b.size() - i - nl) {
   error = "history header contains invalid lengths"; return false;
 }
 std::string sn(reinterpret_cast<const char*>(b.data() + i), nl); i += nl;
 ChannelHistory d; d.unread = unread;
 d.draft.assign(reinterpret_cast<const char*>(b.data() + i), static_cast<size_t>(dl));
 i += static_cast<size_t>(dl);
 while(i<b.size()){if(b.size()-i<12){error="history record header is truncated";return false;}uint64_t len=get64(&b[i]);i+=8;if(len>b.size()-i-4){error="history record is truncated";return false;}const size_t end=i+static_cast<size_t>(len);if(get32(&b[end])!=crc32(&b[i],static_cast<size_t>(len))){error="history record checksum failed";return false;}if(len<14){error="history record is invalid";return false;}StoredUiMessage m;m.timestamp=get32(&b[i]);i+=4;uint8_t dir=b[i++],sl=b[i++];uint64_t tl=get64(&b[i]);i+=8;if(dir>1||sl>32||tl>end-i||i+sl+tl!=end){error="history record lengths are invalid";return false;}m.outgoing=dir;m.state.assign((char*)&b[i],sl);i+=sl;m.text.assign((char*)&b[i],static_cast<size_t>(tl));i+=static_cast<size_t>(tl);if(i!=end){error="history record has trailing data";return false;}d.messages.push_back(std::move(m));i=end+4;}
 if(sk==key&&si==slot&&sn==name&&sfp==fp){out=std::move(d);matched=true;}return true;
}

bool ChannelHistoryStore::openPaged(const std::vector<uint8_t>& key,uint8_t slot,const std::string& name,const std::vector<uint8_t>& fp,ChannelHistoryIndex& index,bool& matched,std::string& error)const{
 index={};matched=false;const std::string path=pathFor(key,slot,name,fp);if(path.empty()){error="Companion public key is not verified";return false;}
 index.path=path;index.companion_public_key=key;index.channel_index=slot;index.channel_name=name;index.secret_fingerprint=fp;
 int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0&&errno==ENOENT){matched=true;const std::string draft_path=path+".draft";int df=::open(draft_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(df>=0){struct stat ds{};if(::fstat(df,&ds)==0&&S_ISREG(ds.st_mode)&&ds.st_size>=0&&static_cast<uint64_t>(ds.st_size)<=std::numeric_limits<size_t>::max()){index.draft.resize(static_cast<size_t>(ds.st_size));if(!index.draft.empty()&&!readAt(df,0,reinterpret_cast<uint8_t*>(index.draft.data()),index.draft.size())){::close(df);error="cannot read channel draft";return false;}}::close(df);}return true;}if(fd<0){error="cannot open history: "+std::string(std::strerror(errno));return false;}
 uint8_t magic[4]{};bool is_mch3=readAt(fd,0,magic,sizeof(magic))&&std::equal(kMagic.begin(),kMagic.end(),magic);::close(fd);
 if(!is_mch3){ChannelHistory old;bool old_matched=false;if(!load(key,slot,name,fp,old,old_matched,error))return false;if(!old_matched)return true;if(!save(key,slot,name,fp,old,error))return false;}
 fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot reopen history";return false;}struct stat st{};uint8_t header[86]{};
 if(::fstat(fd,&st)!=0||!S_ISREG(st.st_mode)||st.st_size<86||!readAt(fd,0,header,sizeof(header))||!std::equal(kMagic.begin(),kMagic.end(),header)){::close(fd);error="history header is invalid";return false;}
 size_t p=4;std::vector<uint8_t> stored_key(header+p,header+p+32);p+=32;const uint8_t stored_slot=header[p++],name_len=header[p++];std::vector<uint8_t> stored_fp(header+p,header+p+32);p+=32;
 index.path=path;index.file_exists=true;index.unread_offset=p;index.unread=get64(header+p);p+=8;const uint64_t draft_len=get64(header+p);p+=8;
 if(name_len>32||p+name_len>static_cast<size_t>(st.st_size)||draft_len>static_cast<uint64_t>(st.st_size)-p-name_len){::close(fd);error="history header lengths are invalid";index={};return false;}
 std::vector<uint8_t> name_bytes(name_len);if(name_len&&!readAt(fd,p,name_bytes.data(),name_len)){::close(fd);error="cannot read history name";index={};return false;}p+=name_len;
 if(draft_len>std::numeric_limits<size_t>::max()){::close(fd);error="history draft is too large for this platform";index={};return false;}index.draft.resize(static_cast<size_t>(draft_len));if(draft_len&&!readAt(fd,p,reinterpret_cast<uint8_t*>(index.draft.data()),index.draft.size())){::close(fd);error="cannot read history draft";index={};return false;}p+=static_cast<size_t>(draft_len);
 if(stored_key!=key||stored_slot!=slot||stored_fp!=fp||std::string(name_bytes.begin(),name_bytes.end())!=name){::close(fd);index={};return true;}
 const uint64_t file_end=static_cast<uint64_t>(st.st_size);index.valid_end=p;
 while(index.valid_end<file_end){uint8_t prefix[8];if(file_end-index.valid_end<12||!readAt(fd,index.valid_end,prefix,8))break;const uint64_t len=get64(prefix);if(len<14||len>file_end-index.valid_end-12)break;index.record_offsets.push_back(index.valid_end);index.valid_end+=8+len+4;}
 ::close(fd);matched=true;
 const std::string draft_path=path+".draft";int df=::open(draft_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(df>=0){struct stat ds{};if(::fstat(df,&ds)==0&&S_ISREG(ds.st_mode)&&ds.st_size>=0&&static_cast<uint64_t>(ds.st_size)<=std::numeric_limits<size_t>::max()){index.draft.resize(static_cast<size_t>(ds.st_size));if(!index.draft.empty()&&!readAt(df,0,reinterpret_cast<uint8_t*>(index.draft.data()),index.draft.size())){::close(df);error="cannot read channel draft";return false;}}::close(df);}
 const std::string state_path=path+".states";int sf=::open(state_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(sf>=0){struct stat ss{};if(::fstat(sf,&ss)==0&&S_ISREG(ss.st_mode)){uint64_t at=0,end=static_cast<uint64_t>(ss.st_size);while(end-at>=45){uint8_t rec[45];if(!readAt(sf,at,rec,sizeof(rec))||get32(rec+41)!=crc32(rec,41))break;const uint64_t msg=get64(rec);const uint8_t sl=rec[8];if(sl<=32&&msg<index.record_offsets.size())index.state_overrides[static_cast<size_t>(msg)]=std::string(reinterpret_cast<char*>(rec+9),sl);at+=45;}index.state_valid_end=at;}::close(sf);}
 return true;
}

bool ChannelHistoryStore::loadPage(const ChannelHistoryIndex& index,size_t begin,size_t count,std::vector<StoredUiMessage>& page,std::string& error)const{
 error.clear();page.clear();if(begin>=index.record_offsets.size()||count==0)return true;int fd=::open(index.path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot open history page";return false;}const size_t end=begin+std::min(count,index.record_offsets.size()-begin);
 for(size_t n=begin;n<end;++n){uint8_t h[8];const uint64_t off=index.record_offsets[n];if(!readAt(fd,off,h,8)){error="history page record is truncated";break;}const uint64_t len=get64(h);if(len>std::numeric_limits<size_t>::max()){error="history page record is too large";break;}std::vector<uint8_t> r(static_cast<size_t>(len));uint8_t sum[4];if(!readAt(fd,off+8,r.data(),r.size())||!readAt(fd,off+8+len,sum,4)||get32(sum)!=crc32(r.data(),r.size())||r.size()<14){error="history page checksum failed";break;}StoredUiMessage m;m.timestamp=get32(r.data());size_t p=4;const uint8_t dir=r[p++],sl=r[p++];const uint64_t tl=get64(r.data()+p);p+=8;if(dir>1||sl>32||tl>r.size()-p||p+sl+tl!=r.size()){error="history page record lengths are invalid";break;}m.outgoing=dir;m.state.assign(reinterpret_cast<char*>(r.data()+p),sl);p+=sl;m.text.assign(reinterpret_cast<char*>(r.data()+p),static_cast<size_t>(tl));auto override=index.state_overrides.find(n);if(override!=index.state_overrides.end())m.state=override->second;page.push_back(std::move(m));}
 ::close(fd);return error.empty();
}

bool ChannelHistoryStore::append(ChannelHistoryIndex& index,const StoredUiMessage& m,size_t& message_index,std::string& error)const{
 if(index.path.empty()||m.state.size()>32){error="invalid channel history append";return false;}
 if(!index.file_exists){ChannelHistory empty;if(!save(index.companion_public_key,index.channel_index,index.channel_name,index.secret_fingerprint,empty,error))return false;ChannelHistoryIndex initialized;bool matched=false;if(!openPaged(index.companion_public_key,index.channel_index,index.channel_name,index.secret_fingerprint,initialized,matched,error)||!matched)return false;index=std::move(initialized);}
 std::vector<uint8_t> r;put32(r,m.timestamp);put8(r,m.outgoing?1:0);put8(r,static_cast<uint8_t>(m.state.size()));put64(r,m.text.size());r.insert(r.end(),m.state.begin(),m.state.end());r.insert(r.end(),m.text.begin(),m.text.end());std::vector<uint8_t> rec;put64(rec,r.size());rec.insert(rec.end(),r.begin(),r.end());put32(rec,crc32(r.data(),r.size()));
 int fd=::open(index.path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot append channel history";return false;}if(::ftruncate(fd,static_cast<off_t>(index.valid_end))!=0||::lseek(fd,static_cast<off_t>(index.valid_end),SEEK_SET)<0||!writeAll(fd,rec.data(),rec.size())||::fsync(fd)!=0){int e=errno;::ftruncate(fd,static_cast<off_t>(index.valid_end));::close(fd);error="cannot append channel history: "+std::string(std::strerror(e));return false;}::close(fd);message_index=index.record_offsets.size();index.record_offsets.push_back(index.valid_end);index.valid_end+=rec.size();return true;
}

bool ChannelHistoryStore::setUnread(ChannelHistoryIndex& index,uint64_t unread,std::string& error)const{int fd=::open(index.path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);uint8_t bytes[8];for(int i=0;i<8;i++)bytes[i]=static_cast<uint8_t>(unread>>(8*i));if(fd<0||!writeAt(fd,index.unread_offset,bytes,8)||::fsync(fd)!=0){if(fd>=0)::close(fd);error="cannot update channel unread count";return false;}::close(fd);index.unread=unread;return true;}

bool ChannelHistoryStore::updateState(ChannelHistoryIndex& index,size_t message_index,const std::string& state,std::string& error)const{if(message_index>=index.record_offsets.size()||state.size()>32){error="invalid channel history state update";return false;}std::vector<uint8_t> r(8+1+32+4);for(int i=0;i<8;i++)r[i]=static_cast<uint8_t>(message_index>>(8*i));r[8]=static_cast<uint8_t>(state.size());std::copy(state.begin(),state.end(),r.begin()+9);const uint32_t sum=crc32(r.data(),41);for(int i=0;i<4;i++)r[41+i]=static_cast<uint8_t>(sum>>(8*i));const std::string path=index.path+".states";int fd=::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);if(fd<0){error="cannot create channel message state journal";return false;}if(::ftruncate(fd,static_cast<off_t>(index.state_valid_end))!=0||::lseek(fd,static_cast<off_t>(index.state_valid_end),SEEK_SET)<0||!writeAll(fd,r.data(),r.size())||::fsync(fd)!=0){int e=errno;::ftruncate(fd,static_cast<off_t>(index.state_valid_end));::close(fd);error="cannot save channel message state: "+std::string(std::strerror(e));return false;}::close(fd);index.state_valid_end+=r.size();index.state_overrides[message_index]=state;return true;}

bool ChannelHistoryStore::setDraft(ChannelHistoryIndex& index,const std::string& draft,std::string& error)const{std::vector<uint8_t> bytes(draft.begin(),draft.end());if(!writeSnapshot(index.path+".draft",bytes,error))return false;index.draft=draft;return true;}

bool ChannelHistoryStore::save(const std::vector<uint8_t>& key,uint8_t slot,const std::string& name,const std::vector<uint8_t>& fp,const ChannelHistory& h,std::string& error)const{
 if(key.size()!=32){error="Companion public key is not verified";return false;}if(fp.size()!=32||name.size()>32){error="channel identity is invalid";return false;}
 std::vector<uint8_t>b(kMagic.begin(),kMagic.end());b.insert(b.end(),key.begin(),key.end());put8(b,slot);put8(b,(uint8_t)name.size());b.insert(b.end(),fp.begin(),fp.end());put64(b,h.unread);put64(b,h.draft.size());b.insert(b.end(),name.begin(),name.end());b.insert(b.end(),h.draft.begin(),h.draft.end());
 for(const auto&m:h.messages){if(m.state.size()>32){error="message state is invalid";return false;}std::vector<uint8_t>r;put32(r,m.timestamp);put8(r,m.outgoing?1:0);put8(r,(uint8_t)m.state.size());put64(r,m.text.size());r.insert(r.end(),m.state.begin(),m.state.end());r.insert(r.end(),m.text.begin(),m.text.end());put64(b,r.size());b.insert(b.end(),r.begin(),r.end());put32(b,crc32(r.data(),r.size()));}
 return writeSnapshot(pathFor(key,slot,name,fp),b,error);
}
bool ChannelHistoryStore::mergeBackup(const std::vector<uint8_t>& key, uint8_t slot,
                                      const std::string& name, const std::vector<uint8_t>& fp,
                                      const ChannelHistory& backup, std::string& error) const {
  ChannelHistoryIndex index;
  bool matched = false;
  if (!openPaged(key, slot, name, fp, index, matched, error)) return false;
  const bool had_current = index.file_exists && matched;
  ChannelHistory current;
  if (had_current) {
    current.unread = index.unread;
    current.draft = index.draft;
    constexpr size_t page_size = 128;
    for (size_t begin = 0; begin < index.record_offsets.size(); begin += page_size) {
      std::vector<StoredUiMessage> page;
      if (!loadPage(index, begin, page_size, page, error)) return false;
      current.messages.insert(current.messages.end(),
                              std::make_move_iterator(page.begin()),
                              std::make_move_iterator(page.end()));
    }
  }
  std::map<std::string, size_t> have;
  for (const auto& message : current.messages) ++have[recordKey(message)];
  std::map<std::string, size_t> seen;
  for (const auto& message : backup.messages) {
    const auto key_value = recordKey(message);
    if (seen[key_value]++ >= have[key_value]) current.messages.push_back(message);
  }
  std::stable_sort(current.messages.begin(), current.messages.end(),
                   [](const auto& left, const auto& right) { return left.timestamp < right.timestamp; });
  if (!had_current) {
    current.unread = backup.unread;
    current.draft = backup.draft;
  }
  if (!save(key, slot, name, fp, current, error)) return false;
  if (had_current && ::unlink((index.path + ".states").c_str()) != 0 && errno != ENOENT) {
    error = "history merged but could not remove old delivery-state journal";
    return false;
  }
  return true;
}

} // namespace meshcore_linux
