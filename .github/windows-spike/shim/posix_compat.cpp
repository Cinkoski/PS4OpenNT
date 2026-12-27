// Throwaway trial shim: just enough POSIX for the ntfsimg tool of LiberNT on mingw.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <posix_compat.h>
#include <stdlib.h>
extern "C" { int _CRT_glob = 0; }
static_assert(sizeof(off_t) == 8, "build every file with _FILE_OFFSET_BITS=64");
struct Bin { Bin(){ _fmode = _O_BINARY;
 // The standard streams are open already, in text mode; --cat writes file data to stdout.
 _setmode(0, _O_BINARY); _setmode(1, _O_BINARY); } }; static Bin bin;
static ssize_t io(int fd, void* b, size_t n, off_t o, bool w){
 HANDLE h=(HANDLE)_get_osfhandle(fd); OVERLAPPED v={}; DWORD d=0; v.Offset=(DWORD)o; v.OffsetHigh=(DWORD)((uint64_t)o>>32);
 if(n>0x40000000)n=0x40000000;
 BOOL k=w?WriteFile(h,b,(DWORD)n,&d,&v):ReadFile(h,b,(DWORD)n,&d,&v);
 if(!k){ if(!w&&GetLastError()==ERROR_HANDLE_EOF)return 0; errno=GetLastError()==ERROR_DISK_FULL?ENOSPC:EIO; return -1;} return d;}
extern "C" ssize_t pread(int f,void*b,size_t n,off_t o){return io(f,b,n,o,false);}
extern "C" ssize_t pwrite(int f,const void*b,size_t n,off_t o){return io(f,(void*)b,n,o,true);}
extern "C" int fsync(int f){return _commit(f);}
extern "C" int flock(int,int){return 0;}
extern "C" uid_t getuid(void){return 0;}
extern "C" gid_t getgid(void){return 0;}
extern "C" ssize_t getline(char**l,size_t*c,FILE*f){size_t n=0;int ch;while((ch=getc(f))!=EOF){if(n+2>*c){size_t m=*c?*c*2:256;char*p=(char*)realloc(*l,m);if(!p)return -1;*l=p;*c=m;}(*l)[n++]=(char)ch;if(ch=='\n')break;}if(!n)return -1;(*l)[n]=0;return n;}
