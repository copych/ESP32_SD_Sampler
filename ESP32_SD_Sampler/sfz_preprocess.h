#pragma once
#include "sfz_parser.h"

namespace sfz {
template<class Read> bool needsPreprocessing(Read read,uint32_t size,Error& error) {
    bool quote=false,block=false,comment=false,begin=true;
    for(uint32_t at=0;at<size;++at) {
        const int c=read(at); if(c<0) return error.set(1,"Cannot scan SFZ directives");
        if(!at && c==0xef && read(1)==0xbb && read(2)==0xbf) {at=2;continue;}
        if(comment) { if(c=='\n') {comment=false;begin=true;}continue; }
        if(block) {if(c=='*' && read(at+1)=='/') {block=false;++at;} if(c=='\n') begin=true;continue;}
        if(!quote && c=='/' && (read(at+1)=='/' || read(at+1)=='*')) {comment=read(at+1)=='/';block=!comment;++at;continue;}
        if(c=='$' || (!quote && begin && c=='#')) return true;
        if(c=='"') quote=!quote;
        if(c=='\n') begin=true;else if(c!=' ' && c!='\t' && c!='\r') begin=false;
    }
    return false;
}
// Loader-only bounded textual include/macro expansion. Allocate this cold
// workspace in PSRAM; the include stack is iterative, not the C++ call stack.
struct Preprocessor {
    static constexpr unsigned maxFiles=32,maxDepth=8,maxMacros=32,maxIncludes=64;
    struct Macro { char name[32]{},value[128]{}; } macros[maxMacros];
    struct Frame { unsigned file=0;uint32_t pos=0,line=1;bool begin=true,quote=false,block=false,comment=false; } frames[maxDepth];
    unsigned macroCount=0,depth=0,includes=0;
    uint32_t bytes=0,inputBytes=0;
    char directive[256]{};
    static bool ident(int c) { return (c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='_'; }
    template<class Write> bool put(char c,Write& write,Error& error,uint32_t line) {
        if(bytes==maxTextBytes) return error.set(line,"Expanded SFZ exceeds byte limit");
        ++bytes; return write(c) || error.set(line,"Expanded SFZ output failed");
    }
    template<class Write> bool expand(const char* text,Write& write,Error& error,uint32_t line,unsigned recursion=0) {
        if(recursion==8) return error.set(line,"Recursive or excessive SFZ macro expansion");
        while(*text) {
            if(*text!='$') { if(!put(*text++,write,error,line)) return false;continue; }
            ++text; char name[32];unsigned n=0;
            while(ident(*text)) { if(n+1==sizeof(name)) return error.set(line,"Macro name too long"); name[n++]=*text++; }
            name[n]=0; unsigned id=0;
            for(;id<macroCount && strcmp(macros[id].name,name);++id) {}
            if(!n || id==macroCount) return error.set(line,"Undefined SFZ macro",name);
            if(!expand(macros[id].value,write,error,line,recursion+1)) return false;
        }
        return true;
    }
    template<class Read,class Open,class Write>
    bool run(Read read,Open open,Write write,Error& error) {
        macroCount=depth=includes=0;bytes=inputBytes=0;frames[0]=Frame{};
        auto peek=[&](Frame& f,uint32_t ahead=0) { return read(f.file,f.pos+ahead); };
        auto take=[&](Frame& f) {
            const int c=peek(f);
            if(c>=0) { ++f.pos;if(c=='\n') ++f.line; if(++inputBytes>2*maxTextBytes) error.set(f.line,"SFZ include input budget exceeded"); }
            return c;
        };
        while(!error.message) {
            Frame& f=frames[depth]; int c=peek(f);
            if(c==-2) return error.set(f.line,"SFZ preprocessing read failed");
            if(c==-1) {
                if(f.block || f.quote) return error.set(f.line,"Unterminated included comment/string");
                if(!depth) return true;
                if(!put('\n',write,error,f.line)) return false;
                --depth;continue;
            }
            if(!f.pos && c==0xef && peek(f,1)==0xbb && peek(f,2)==0xbf) {take(f);take(f);take(f);continue;}
            if(f.comment) {
                take(f);if(!put(char(c),write,error,f.line)) return false;
                if(c=='\n') {f.comment=false;f.begin=true;} continue;
            }
            if(f.block) {
                take(f);if(!put(char(c),write,error,f.line)) return false;
                if(c=='*' && peek(f)=='/') {take(f);if(!put('/',write,error,f.line)) return false;f.block=false;}
                if(c=='\n') f.begin=true;
                continue;
            }
            if(!f.quote && c=='/' && (peek(f,1)=='/' || peek(f,1)=='*')) {
                const int next=peek(f,1);take(f);take(f);
                if(!put('/',write,error,f.line) || !put(char(next),write,error,f.line)) return false;
                f.comment=next=='/';f.block=next=='*';continue;
            }
            if(!f.quote && f.begin && c=='#') {
                take(f);unsigned n=0;
                while((c=peek(f))>=0 && c!='\n') {
                    if(n+1==sizeof(directive)) return error.set(f.line,"SFZ directive too long");
                    directive[n++]=char(take(f));
                }
                if(c==-2) return error.set(f.line,"SFZ directive read failed");
                directive[n]=0;
                // Strip trailing line comments without damaging quoted paths.
                bool quoted=false;
                for(unsigned j=0;j<n;++j) {
                    if(directive[j]=='"') quoted=!quoted;
                    if(!quoted && directive[j]=='/' && directive[j+1]=='/') {directive[j]=0;break;}
                }
                char* at=directive;while(*at==' ' || *at=='\t') ++at;
                char* command=at;while(ident(*at)) ++at;
                if(*at!=' ' && *at!='\t') return error.set(f.line,"Invalid SFZ directive");
                *at++=0;while(*at==' ' || *at=='\t') ++at;
                char* end=at+strlen(at);while(end>at && (end[-1]==' ' || end[-1]=='\t' || end[-1]=='\r')) *--end=0;
                if(!strcmp(command,"define")) {
                    if(*at++!='$') return error.set(f.line,"SFZ macro name must begin with $");
                    char* name=at;while(ident(*at)) ++at;
                    if(at==name || size_t(at-name)>=sizeof(macros[0].name) || (*at && *at!=' ' && *at!='\t'))
                        return error.set(f.line,"Invalid SFZ macro name");
                    if(*at) *at++=0;while(*at==' ' || *at=='\t') ++at;
                    if(strlen(at)>=sizeof(macros[0].value)) return error.set(f.line,"SFZ macro value too long");
                    unsigned id=0;for(;id<macroCount && strcmp(macros[id].name,name);++id) {}
                    if(id==maxMacros) return error.set(f.line,"Too many SFZ macros");
                    if(id==macroCount) ++macroCount;
                    strcpy(macros[id].name,name);strcpy(macros[id].value,at);
                } else if(!strcmp(command,"include")) {
                    char name[pathCapacity];unsigned length=0;
                    // This local sink counts bytes separately from expanded SFZ.
                    const uint32_t saved=bytes;
                    bytes=0;
                    auto append=[&](char ch) { if(length+1==sizeof(name)) return false;name[length++]=ch;return true; };
                    if(!expand(at,append,error,f.line)) return false;
                    bytes=saved;name[length]=0;
                    if(length<3 || name[0]!='"' || name[length-1]!='"') return error.set(f.line,"Include path must be double quoted");
                    name[length-1]=0;
                    if(depth+1==maxDepth || ++includes>maxIncludes) return error.set(f.line,"SFZ include depth/count exceeded");
                    const int file=open(name+1,f.line);
                    if(file<0) return error.message?false:error.set(f.line,"Cannot resolve SFZ include",name+1);
                    for(unsigned i=0;i<=depth;++i) if(frames[i].file==unsigned(file)) return error.set(f.line,"Recursive SFZ include",name+1);
                    // Finish the parent directive line before entering the child.
                    if(peek(f)=='\n') take(f);f.begin=true;
                    if(!put('\n',write,error,f.line)) return false;
                    frames[++depth]=Frame{};frames[depth].file=unsigned(file);continue;
                } else return error.set(f.line,"Unsupported SFZ directive",command);
                if(!put('\n',write,error,f.line)) return false;
                if(peek(f)=='\n') take(f);f.begin=true;continue;
            }
            if(c=='$') {
                char token[33];unsigned n=0;token[n++]=char(take(f));
                while(ident(peek(f))) {
                    if(n+1==sizeof(token)) return error.set(f.line,"Macro name too long");token[n++]=char(take(f));
                }
                token[n]=0;if(!expand(token,write,error,f.line)) return false;f.begin=false;continue;
            }
            take(f);if(!put(char(c),write,error,f.line)) return false;
            if(c=='"') f.quote=!f.quote;
            if(c=='\n') f.begin=true;else if(c!=' ' && c!='\t' && c!='\r') f.begin=false;
        }
        return false;
    }
};
} // namespace sfz
