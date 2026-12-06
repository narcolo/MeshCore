#include "DirectMessageHistoryStore.h"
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
namespace meshcore_linux { namespace {
constexpr std::array<uint8_t,4> kLegacy{{'M','C','D','1'}};
constexpr std::array<uint8_t,4> kMagic{{'M','C','D','2'}};
void p8(std::vector<uint8_t>&b,uint8_t v){b.push_back(v);} void p16(std::vector<uint8_t>&b,uint16_t v){b.push_back(v);b.push_back(v>>8);} void p32(std::vector<uint8_t>&b,uint32_t v){for(int i=0;i<4;i++)b.push_back(v>>(8*i));} void p64(std::vector<uint8_t>&b,uint64_t v){for(int i=0;i<8;i++)b.push_back(v>>(8*i));}
uint16_t g16(const uint8_t*p){return uint16_t(p[0])|(uint16_t(p[1])<<8);} uint32_t g32(const uint8_t*p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);} uint64_t g64(const uint8_t*p){uint64_t v=0;for(int i=0;i<8;i++)v|=uint64_t(p[i])<<(8*i);return v;}
uint32_t crc(const uint8_t*d,size_t n){uint32_t c=0xffffffffu;for(size_t i=0;i<n;i++){c^=d[i];for(int j=0;j<8;j++)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return ~c;}
std::string hx(const std::vector<uint8_t>&k){static constexpr char x[]="0123456789abcdef";std::string s;for(auto b:k){s+=x[b>>4];s+=x[b&15];}return s;}
bool readAll(int fd,std::vector<uint8_t>&b){std::array<uint8_t,8192>x{};for(;;){ssize_t n=::read(fd,x.data(),x.size());if(n>0)b.insert(b.end(),x.begin(),x.begin()+n);else if(!n)return true;else if(errno!=EINTR)return false;}}
bool writeAll(int fd,const uint8_t*p,size_t n){size_t o=0;while(o<n){ssize_t w=::write(fd,p+o,n-o);if(w>0)o+=size_t(w);else if(w<0&&errno==EINTR)continue;else return false;}return true;}
bool readAt(int fd,uint64_t offset,uint8_t*p,size_t n){size_t o=0;while(o<n){ssize_t r=::pread(fd,p+o,n-o,static_cast<off_t>(offset+o));if(r>0)o+=static_cast<size_t>(r);else if(r<0&&errno==EINTR)continue;else return false;}return true;}
bool writeAt(int fd,uint64_t offset,const uint8_t*p,size_t n){size_t o=0;while(o<n){ssize_t r=::pwrite(fd,p+o,n-o,static_cast<off_t>(offset+o));if(r>0)o+=static_cast<size_t>(r);else if(r<0&&errno==EINTR)continue;else return false;}return true;}
std::string rk(const StoredDirectMessage&m){std::ostringstream s;s<<m.sender_timestamp<<'|'<<m.received_timestamp<<'|'<<m.outgoing<<'|'<<unsigned(m.path_len)<<'|'<<m.text.size()<<':'<<m.text;return s.str();}
bool atomicWrite(const std::string&path,const std::vector<uint8_t>&b,std::string&err){std::filesystem::path target(path);std::error_code ec;std::filesystem::create_directories(target.parent_path(),ec);if(ec||::chmod(target.parent_path().c_str(),0700)!=0){err="cannot create direct history directory";return false;}std::string t=path+".tmp.XXXXXX";std::vector<char> n(t.begin(),t.end());n.push_back(0);int fd=mkstemp(n.data());if(fd<0){err="cannot create direct history snapshot: "+std::string(strerror(errno));return false;}fcntl(fd,F_SETFD,FD_CLOEXEC);fchmod(fd,0600);bool ok=writeAll(fd,b.data(),b.size())&&fsync(fd)==0;int e=errno;close(fd);t=n.data();if(!ok||rename(t.c_str(),path.c_str())!=0){int re=errno;unlink(t.c_str());err="cannot atomically save direct history: "+std::string(strerror(ok?re:e));return false;}int d=open(target.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(d<0){err="cannot open direct history directory";return false;}ok=fsync(d)==0;close(d);if(!ok){err="cannot sync direct history directory";return false;}return true;}
} // namespace
DirectMessageHistoryStore::DirectMessageHistoryStore(std::string d):directory_(std::move(d)){}
std::string DirectMessageHistoryStore::pathFor(const std::vector<uint8_t>&l,const std::vector<uint8_t>&r)const{if(l.size()!=32||r.size()!=32)return {};return directory_+"/direct-history-v1-"+hx(l)+"-"+hx(r)+".bin";}
bool DirectMessageHistoryStore::load(const std::vector<uint8_t>&local,const std::vector<uint8_t>&remote,std::vector<StoredDirectMessage>&out,uint64_t&unread,std::string&error)const{
 out.clear();unread=0;std::string path=pathFor(local,remote);if(path.empty()){error="full Companion and contact public keys are required";return false;}int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){if(errno==ENOENT)return true;error="cannot open direct history: "+std::string(strerror(errno));return false;}struct stat st{};std::vector<uint8_t>b;bool ok=fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&readAll(fd,b);close(fd);if(!ok||b.size()<76){error="direct history is truncated or unreadable";return false;}
 bool legacy=std::equal(kLegacy.begin(),kLegacy.end(),b.begin()),current=std::equal(kMagic.begin(),kMagic.end(),b.begin());if(!legacy&&!current){error="direct history has invalid format";return false;}if(!std::equal(local.begin(),local.end(),b.begin()+4)||!std::equal(remote.begin(),remote.end(),b.begin()+36)){error="direct history belongs to a different key pair";return false;}
 if(legacy){if(b.size()<78||g32(&b[b.size()-4])!=crc(b.data(),b.size()-4)){error="legacy direct history is invalid";return false;}size_t i=68;uint16_t count=g16(&b[i]);i+=2;unread=g32(&b[i]);i+=4;std::vector<StoredDirectMessage> v;for(uint32_t n=0;n<count;n++){if(i+13>b.size()-4){error="truncated legacy direct history";return false;}StoredDirectMessage m;m.sender_timestamp=g32(&b[i]);i+=4;m.received_timestamp=g32(&b[i]);i+=4;uint8_t flags=b[i++];m.outgoing=flags&1;m.path_len=b[i++];uint8_t sl=b[i++];uint16_t tl=g16(&b[i]);i+=2;if(flags>1||sl>32||i+sl+tl>b.size()-4){error="invalid legacy direct message";return false;}m.state.assign((char*)&b[i],sl);i+=sl;m.text.assign((char*)&b[i],tl);i+=tl;v.push_back(std::move(m));}if(i!=b.size()-4){error="legacy direct history has trailing bytes";return false;}out=std::move(v);return true;}
 size_t i=68;if(b.size()<76){error="direct history header is truncated";return false;}unread=g64(&b[i]);i+=8;std::vector<StoredDirectMessage> v;while(i<b.size()){if(b.size()-i<12){error="direct history record header is truncated";return false;}uint64_t len=g64(&b[i]);i+=8;if(len>b.size()-i-4||len<19){error="direct history record is truncated";return false;}size_t end=i+(size_t)len;if(g32(&b[end])!=crc(&b[i],(size_t)len)){error="direct history record checksum failed";return false;}StoredDirectMessage m;m.sender_timestamp=g32(&b[i]);i+=4;m.received_timestamp=g32(&b[i]);i+=4;uint8_t flags=b[i++];m.outgoing=flags&1;m.path_len=b[i++];uint8_t sl=b[i++];uint64_t tl=g64(&b[i]);i+=8;if(flags>1||sl>32||tl>end-i||i+sl+tl!=end){error="invalid direct history record lengths";return false;}m.state.assign((char*)&b[i],sl);i+=sl;m.text.assign((char*)&b[i],(size_t)tl);i+=(size_t)tl;if(i!=end){error="direct history record has trailing data";return false;}v.push_back(std::move(m));i=end+4;}out=std::move(v);return true;
}

bool DirectMessageHistoryStore::openPaged(const std::vector<uint8_t>&local,const std::vector<uint8_t>&remote,DirectMessageHistoryIndex&index,std::string&error,bool create_if_missing)const{
 index={};const std::string path=pathFor(local,remote);if(path.empty()){error="full Companion and contact public keys are required";return false;}int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0&&errno==ENOENT){if(!create_if_missing){index.path=path;index.local_public_key=local;index.remote_public_key=remote;const std::string draft_path=path+".draft";int df=::open(draft_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(df>=0){struct stat ds{};if(::fstat(df,&ds)==0&&S_ISREG(ds.st_mode)&&ds.st_size>=0&&static_cast<uint64_t>(ds.st_size)<=std::numeric_limits<size_t>::max()){index.draft.resize(static_cast<size_t>(ds.st_size));if(!index.draft.empty()&&!readAt(df,0,reinterpret_cast<uint8_t*>(index.draft.data()),index.draft.size())){::close(df);error="cannot read direct draft";return false;}}::close(df);}return true;}if(!save(local,remote,{},0,error))return false;return openPaged(local,remote,index,error,false);}if(fd<0){error="cannot open direct history";return false;}uint8_t magic[4]{};bool current=readAt(fd,0,magic,4)&&std::equal(kMagic.begin(),kMagic.end(),magic);::close(fd);
 if(!current){std::vector<StoredDirectMessage> old;uint64_t unread=0;if(!load(local,remote,old,unread,error))return false;if(!save(local,remote,old,unread,error))return false;}
 fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot reopen direct history";return false;}struct stat st{};uint8_t header[76]{};if(::fstat(fd,&st)!=0||!S_ISREG(st.st_mode)||st.st_size<76||!readAt(fd,0,header,sizeof(header))||!std::equal(kMagic.begin(),kMagic.end(),header)||!std::equal(local.begin(),local.end(),header+4)||!std::equal(remote.begin(),remote.end(),header+36)){::close(fd);error="direct history header is invalid or mismatched";return false;}
 index.path=path;index.local_public_key=local;index.remote_public_key=remote;index.file_exists=true;index.unread_offset=68;index.unread=g64(header+68);index.valid_end=76;const uint64_t file_end=static_cast<uint64_t>(st.st_size);
 while(index.valid_end<file_end){uint8_t prefix[8];if(file_end-index.valid_end<12||!readAt(fd,index.valid_end,prefix,8))break;const uint64_t len=g64(prefix);if(len<19||len>file_end-index.valid_end-12)break;uint8_t meta[9];if(!readAt(fd,index.valid_end+8,meta,sizeof(meta)))break;index.record_offsets.push_back(index.valid_end);const bool outgoing=(meta[8]&1)!=0;index.incoming_received_timestamps.push_back(outgoing?0:g32(meta+4));index.valid_end+=8+len+4;}
 ::close(fd);const std::string draft_path=path+".draft";int df=::open(draft_path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(df>=0){struct stat ds{};if(::fstat(df,&ds)==0&&S_ISREG(ds.st_mode)&&ds.st_size>=0&&static_cast<uint64_t>(ds.st_size)<=std::numeric_limits<size_t>::max()){index.draft.resize(static_cast<size_t>(ds.st_size));if(!index.draft.empty()&&!readAt(df,0,reinterpret_cast<uint8_t*>(index.draft.data()),index.draft.size())){::close(df);error="cannot read direct draft";return false;}}::close(df);}const std::string states=path+".states";int sf=::open(states.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(sf>=0){struct stat ss{};if(::fstat(sf,&ss)==0&&S_ISREG(ss.st_mode)){uint64_t at=0,end=static_cast<uint64_t>(ss.st_size);while(end-at>=45){uint8_t rec[45];if(!readAt(sf,at,rec,45)||g32(rec+41)!=crc(rec,41))break;const uint64_t msg=g64(rec);const uint8_t sl=rec[8];if(sl<=32&&msg<index.record_offsets.size())index.state_overrides[static_cast<size_t>(msg)]=std::string(reinterpret_cast<char*>(rec+9),sl);at+=45;}index.state_valid_end=at;}::close(sf);}return true;
}

bool DirectMessageHistoryStore::loadPage(const DirectMessageHistoryIndex&index,size_t begin,size_t count,std::vector<StoredDirectMessage>&page,std::string&error)const{
 error.clear();page.clear();if(begin>=index.record_offsets.size()||count==0)return true;int fd=::open(index.path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot open direct history page";return false;}const size_t end=begin+std::min(count,index.record_offsets.size()-begin);
 for(size_t n=begin;n<end;n++){uint8_t h[8];const uint64_t off=index.record_offsets[n];if(!readAt(fd,off,h,8)){error="direct history page is truncated";break;}const uint64_t len=g64(h);if(len>std::numeric_limits<size_t>::max()){error="direct history page record too large";break;}std::vector<uint8_t> r(static_cast<size_t>(len));uint8_t sum[4];if(!readAt(fd,off+8,r.data(),r.size())||!readAt(fd,off+8+len,sum,4)||g32(sum)!=crc(r.data(),r.size())||r.size()<19){error="direct history page checksum failed";break;}StoredDirectMessage m;m.sender_timestamp=g32(r.data());size_t p=4;m.received_timestamp=g32(r.data()+p);p+=4;uint8_t flags=r[p++];m.path_len=r[p++];uint8_t sl=r[p++];uint64_t tl=g64(r.data()+p);p+=8;if(flags>1||sl>32||tl>r.size()-p||p+sl+tl!=r.size()){error="direct history page has invalid lengths";break;}m.outgoing=flags&1;m.state.assign(reinterpret_cast<char*>(r.data()+p),sl);p+=sl;m.text.assign(reinterpret_cast<char*>(r.data()+p),static_cast<size_t>(tl));auto ov=index.state_overrides.find(n);if(ov!=index.state_overrides.end())m.state=ov->second;page.push_back(std::move(m));}
 ::close(fd);return error.empty();
}

bool DirectMessageHistoryStore::append(DirectMessageHistoryIndex&index,const StoredDirectMessage&m,size_t&message_index,std::string&error)const{
 if(index.path.empty()||m.state.size()>32){error="invalid direct history append";return false;}if(!index.file_exists){if(!save(index.local_public_key,index.remote_public_key,{},index.unread,error))return false;DirectMessageHistoryIndex initialized;if(!openPaged(index.local_public_key,index.remote_public_key,initialized,error,false))return false;index=std::move(initialized);}std::vector<uint8_t> r;p32(r,m.sender_timestamp);p32(r,m.received_timestamp);p8(r,m.outgoing?1:0);p8(r,m.path_len);p8(r,static_cast<uint8_t>(m.state.size()));p64(r,m.text.size());r.insert(r.end(),m.state.begin(),m.state.end());r.insert(r.end(),m.text.begin(),m.text.end());std::vector<uint8_t> rec;p64(rec,r.size());rec.insert(rec.end(),r.begin(),r.end());p32(rec,crc(r.data(),r.size()));int fd=::open(index.path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);if(fd<0){error="cannot append direct history";return false;}if(::ftruncate(fd,static_cast<off_t>(index.valid_end))!=0||::lseek(fd,static_cast<off_t>(index.valid_end),SEEK_SET)<0||!writeAll(fd,rec.data(),rec.size())||::fsync(fd)!=0){int e=errno;::ftruncate(fd,static_cast<off_t>(index.valid_end));::close(fd);error="cannot append direct history: "+std::string(std::strerror(e));return false;}::close(fd);message_index=index.record_offsets.size();index.record_offsets.push_back(index.valid_end);index.incoming_received_timestamps.push_back(m.outgoing?0:m.received_timestamp);index.valid_end+=rec.size();return true;
}

bool DirectMessageHistoryStore::setUnread(DirectMessageHistoryIndex&index,uint64_t unread,std::string&error)const{int fd=::open(index.path.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);uint8_t b[8];for(int i=0;i<8;i++)b[i]=static_cast<uint8_t>(unread>>(8*i));if(fd<0||!writeAt(fd,index.unread_offset,b,8)||::fsync(fd)!=0){if(fd>=0)::close(fd);error="cannot update direct unread count";return false;}::close(fd);index.unread=unread;return true;}

bool DirectMessageHistoryStore::updateState(DirectMessageHistoryIndex&index,size_t message_index,const std::string&state,std::string&error)const{if(message_index>=index.record_offsets.size()||state.size()>32){error="invalid direct history state update";return false;}std::vector<uint8_t> r(45);for(int i=0;i<8;i++)r[i]=static_cast<uint8_t>(message_index>>(8*i));r[8]=static_cast<uint8_t>(state.size());std::copy(state.begin(),state.end(),r.begin()+9);const uint32_t sum=crc(r.data(),41);for(int i=0;i<4;i++)r[41+i]=static_cast<uint8_t>(sum>>(8*i));const std::string path=index.path+".states";int fd=::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);if(fd<0){error="cannot create direct state journal";return false;}if(::ftruncate(fd,static_cast<off_t>(index.state_valid_end))!=0||::lseek(fd,static_cast<off_t>(index.state_valid_end),SEEK_SET)<0||!writeAll(fd,r.data(),r.size())||::fsync(fd)!=0){int e=errno;::ftruncate(fd,static_cast<off_t>(index.state_valid_end));::close(fd);error="cannot save direct state: "+std::string(std::strerror(e));return false;}::close(fd);index.state_valid_end+=r.size();index.state_overrides[message_index]=state;return true;}
bool DirectMessageHistoryStore::save(const std::vector<uint8_t>&local,const std::vector<uint8_t>&remote,const std::vector<StoredDirectMessage>&messages,uint64_t unread,std::string&error)const{
 std::string path=pathFor(local,remote);if(path.empty()){error="full Companion and contact public keys are required";return false;}std::vector<uint8_t>b(kMagic.begin(),kMagic.end());b.insert(b.end(),local.begin(),local.end());b.insert(b.end(),remote.begin(),remote.end());p64(b,unread);for(const auto&m:messages){if(m.state.size()>32){error="direct message state is invalid";return false;}std::vector<uint8_t>r;p32(r,m.sender_timestamp);p32(r,m.received_timestamp);p8(r,m.outgoing?1:0);p8(r,m.path_len);p8(r,(uint8_t)m.state.size());p64(r,m.text.size());r.insert(r.end(),m.state.begin(),m.state.end());r.insert(r.end(),m.text.begin(),m.text.end());p64(b,r.size());b.insert(b.end(),r.begin(),r.end());p32(b,crc(r.data(),r.size()));}return atomicWrite(path,b,error);
}
bool DirectMessageHistoryStore::setDraft(DirectMessageHistoryIndex& index, const std::string& draft, std::string& error) const {
  std::vector<uint8_t> bytes(draft.begin(), draft.end());
  if (!atomicWrite(index.path + ".draft", bytes, error)) return false;
  index.draft = draft;
  return true;
}

bool DirectMessageHistoryStore::mergeBackup(const std::vector<uint8_t>& local,
                                            const std::vector<uint8_t>& remote,
                                            const std::vector<StoredDirectMessage>& backup,
                                            uint64_t backup_unread,
                                            std::string& error) const {
  DirectMessageHistoryIndex index;
  if (!openPaged(local, remote, index, error, false)) return false;
  const bool had_current = index.file_exists;
  std::vector<StoredDirectMessage> current;
  if (had_current) {
    constexpr size_t page_size = 128;
    for (size_t begin = 0; begin < index.record_offsets.size(); begin += page_size) {
      std::vector<StoredDirectMessage> page;
      if (!loadPage(index, begin, page_size, page, error)) return false;
      current.insert(current.end(), std::make_move_iterator(page.begin()),
                     std::make_move_iterator(page.end()));
    }
  }
  std::map<std::string, size_t> have, seen;
  for (const auto& message : current) ++have[rk(message)];
  for (const auto& message : backup) {
    const std::string key_value = rk(message);
    if (seen[key_value]++ >= have[key_value]) current.push_back(message);
  }
  if (!backup.empty())
    std::stable_sort(current.begin(), current.end(), [](const auto& left, const auto& right) {
      const uint32_t lt = left.outgoing || !left.received_timestamp ? left.sender_timestamp : left.received_timestamp;
      const uint32_t rt = right.outgoing || !right.received_timestamp ? right.sender_timestamp : right.received_timestamp;
      return lt < rt;
    });
  const uint64_t unread = had_current ? index.unread : backup_unread;
  if (!save(local, remote, current, unread, error)) return false;
  if (had_current && ::unlink((index.path + ".states").c_str()) != 0 && errno != ENOENT) {
    error = "direct history merged but could not remove old delivery-state journal";
    return false;
  }
  return true;
}

} // namespace meshcore_linux
