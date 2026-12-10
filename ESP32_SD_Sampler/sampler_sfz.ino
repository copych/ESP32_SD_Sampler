#include "sfz_mapping.h"
#include "sfz_selection.h"
#include "sfz_preprocess.h"
#include "sd_stream.h"
#include <new> // placement construction in explicitly bounded loader storage

namespace {
constexpr unsigned SFZ_MAX_PRESETS = 64;
constexpr unsigned SFZ_MAX_DEPTH = 4;
constexpr unsigned SFZ_MAX_SOURCES = 1024;
constexpr unsigned SFZ_MAX_EXTENTS = 4096;
constexpr unsigned SFZ_MAX_PARAMETERS = 256;

// Load-time only. Bounded exact-capacity table; no paths survive loadSfz().
struct SfzSourceIndex {
  struct Item { uint32_t hash=0,line=1; uint16_t source=UINT16_MAX; char path[sfz::pathCapacity]{}; };
  Item* items=nullptr;
  unsigned count=0,capacity=0;
  ~SfzSourceIndex() { heap_caps_free(items); }
  static char lower(char c) { return c>='A' && c<='Z' ? char(c-'A'+'a') : c; }
  static uint32_t hashPath(const char* p) {
    uint32_t h=2166136261u;
    while(*p) { h^=uint8_t(lower(*p++)); h*=16777619u; }
    return h;
  }
  static bool equal(const char* a,const char* b) {
    while(*a && lower(*a)==lower(*b)) {++a;++b;}
    return lower(*a)==lower(*b);
  }
  static bool inDirectory(const char* path,const char* parent) {
    const char* slash=strrchr(path,'/');
    const size_t length=slash?size_t(slash-path):0;
    if(strlen(parent)!=length) return false;
    for(size_t i=0;i<length;++i) if(lower(path[i])!=lower(parent[i])) return false;
    return true;
  }
  bool allocate(unsigned n) {
    const size_t bytes=size_t(n)*sizeof(Item);
    items=static_cast<Item*>(heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    capacity=items?n:0;
    return items!=nullptr;
  }
  Item* find(const char* path) {
    const uint32_t hash=hashPath(path);
    for(unsigned i=0;i<count;++i)
      if(items[i].hash==hash && equal(items[i].path,path)) return &items[i];
    return nullptr;
  }
  bool add(const char* path,uint32_t line) {
    if(find(path)) return true;
    if(count==capacity) return false;
    Item* item=new(&items[count++]) Item;
    item->hash=hashPath(path); item->line=line;
    memcpy(item->path,path,strlen(path)+1);
    return true;
  }
};

// Vector use is confined to loading. Account for growth before requesting it.
template<class T> bool sfzReserve(std::vector<T>& list, unsigned count) {
  if (count <= list.capacity()) return true;
  const size_t bytes = size_t(count) * sizeof(T);
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < bytes + 2048) return false;
  list.reserve(count);
  return list.capacity() >= count;
}
}

// Paths here are normalized SD-root-relative preset locations, not audio handles.
bool SamplerEngine::resolveEntry(const fpath_t& path, entry_t& result) {
  _Card->setCurrentDir("/");
  const char* text = path.c_str();
  while (*text == '/') ++text;
  while (*text) {
    const char* end = strchr(text, '/');
    const size_t count = end ? size_t(end - text) : strlen(text);
    if (!count || count >= MAX_NAME_LEN) return false;
    char name[MAX_NAME_LEN]; memcpy(name, text, count); name[count] = 0;
    entry_t* found = _Card->findEntry(name);
    if (!found || found->is_end) return false;
    if (!end) { result = *found; return true; }
    if (!found->is_dir) return false;
    // setCurrentDir accepts a single child name; traversal is explicit.
    _Card->setCurrentDir(name);
    text = end + 1;
  }
  return false;
}

void SamplerEngine::scanInstruments(const fpath_t& directory, unsigned depth) {
  if (depth > SFZ_MAX_DEPTH || _folders.size() >= SFZ_MAX_PRESETS) return;
  if (directory.empty()) _Card->setCurrentDir("/");
  else {
    entry_t dir;
    if (!resolveEntry(directory, dir) || !dir.is_dir) return;
    _Card->setCurrentDir(dir.name);
  }
  point_t start = _Card->getCurrentPoint();
  entry_t* ini = _Card->findEntry(INI_FILE);
  if (!directory.empty() && ini && !ini->is_end && !ini->is_dir) {
    if (sfzReserve(_folders, unsigned(_folders.size()) + 1)) _folders.push_back(directory);
    // Existing INI directories retain their prior discovery behavior.
    return;
  }
  _Card->setCurrentPoint(start); _Card->rewindDir();
  while (_folders.size() < SFZ_MAX_PRESETS) {
    entry_t* entry = _Card->nextEntry();
    if (entry->is_end) break;
    const bool dir = entry->is_dir;
    const fname_t name = entry->name;
    if (name == "." || name == "..") continue;
    const size_t length = directory.length() + (directory.empty() ? 0 : 1) + name.length();
    if (length >= MAX_PATH_LEN) { ESP_LOGW("SFZ", "Preset path too long: %s", name.c_str()); continue; }
    fpath_t child = directory;
    if (!child.empty()) child += "/";
    child += name;
    if (dir && depth < SFZ_MAX_DEPTH) {
      point_t resume = _Card->getCurrentPoint();
      scanInstruments(child, depth + 1);
      _Card->setCurrentPoint(resume);
    } else if (!dir) {
      fname_t lower = name; lower.toLowerCase();
      if (lower.endsWith(".sfz") && sfzReserve(_folders, unsigned(_folders.size()) + 1))
        _folders.push_back(child);
    }
  }
}

void SamplerEngine::clearSfzParameters() {
  heap_caps_free(_sfzParameters); _sfzParameters = nullptr;
  _sfzParameterCount = 0; _sfzInstrument = false;
  heap_caps_free(_sfzCandidates); _sfzCandidates=nullptr; _sfzCandidateCount=0;
  memset(_sfzKeyOffsets,0,sizeof(_sfzKeyOffsets));
  memset(_sfzVoiceOffBy,0,sizeof(_sfzVoiceOffBy));
  memset(_sfzVoiceNormalOff,0,sizeof(_sfzVoiceNormalOff));
  _sfzLayerOverflows=_sfzMaxSelectUs=0;
  _sfzControls=sfz::Document{};
  memset(_sfzVoiceParams,255,sizeof(_sfzVoiceParams));
  memset(_sfzVoiceCandidate,255,sizeof(_sfzVoiceCandidate));
  memset(_sfzVoiceGroup,0,sizeof(_sfzVoiceGroup));
}

bool SamplerEngine::loadSfz(const fpath_t& path) {
  [[maybe_unused]] const uint32_t loadBegan=micros();
  entry_t definition;
  if (!resolveEntry(path, definition) || definition.is_dir || definition.size > sfz::maxTextBytes) {
    ESP_LOGE("SFZ", "Cannot open bounded SFZ: %s", path.c_str()); return false;
  }
  const int slash = path.lastIndexOf('/');
  fpath_t base = slash < 0 ? fpath_t("") : fpath_t(path.substring(0, slash).c_str());
  // Independent DMA window: WAV parsing uses sdStreamWindow() while SFZ tokens
  // are still cached. Sharing that window would corrupt the tokenizer's cache.
  struct Scratch {
    uint8_t* text = nullptr;
    sfz::Parameters* params = nullptr;
    uint8_t* expanded=nullptr;
    uint32_t expandedSize=0;
    ~Scratch() { heap_caps_free(text); heap_caps_free(params);heap_caps_free(expanded); }
  } scratch;
  constexpr size_t parameterScratchBytes=SFZ_MAX_PARAMETERS*sizeof(sfz::Parameters)+128*16;
  scratch.text = static_cast<uint8_t*>(heap_caps_aligned_alloc(
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    CONFIG_CACHE_L1_CACHE_LINE_SIZE,
#else
    BYTE_ALIGN
#endif
    BYTES_PER_SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
  scratch.params = static_cast<sfz::Parameters*>(heap_caps_malloc(
    parameterScratchBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if(!scratch.params) scratch.params=static_cast<sfz::Parameters*>(heap_caps_malloc(
    parameterScratchBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!scratch.text || !scratch.params) { ESP_LOGE("SFZ", "Loader scratch allocation failed"); return false; }
  sfz::VelocityPlan plan;
  sfz::Error error;
  {
    SdStreamReader reader(definition.sectors,definition.size,scratch.text,1,SdSectorRead{_Card});
    auto rootByte=[&](uint32_t at)->int {
      if(at>=definition.size) return -1;
      uint8_t b;return reader.read(at,&b,1)?b:-2;
    };
    const bool preprocess=sfz::needsPreprocessing(rootByte,definition.size,error);
    if(error.message) {ESP_LOGE("SFZ","%s: %s",path.c_str(),error.message);return false;}
    if(preprocess) {
      struct Workspace {
        sfz::Preprocessor processor;
        struct File { fpath_t path;entry_t entry; } files[sfz::Preprocessor::maxFiles];
        unsigned count=1;
      };
      struct Owner {
        Workspace* workspace=nullptr;
        ~Owner() {if(workspace) {workspace->~Workspace();heap_caps_free(workspace);}}
      } owner;
      void* storage=heap_caps_malloc(sizeof(Workspace),MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if(!storage) {ESP_LOGE("SFZ","Cannot allocate bounded preprocessing workspace in PSRAM");return false;}
      owner.workspace=new(storage) Workspace{};auto& workspace=*owner.workspace;
      workspace.files[0].path=path;
      unsigned active=UINT32_MAX;
      alignas(SdStreamReader) uint8_t readerStorage[sizeof(SdStreamReader)];
      SdStreamReader* current=nullptr;
      auto sourceByte=[&](unsigned file,uint32_t at)->int {
        const entry_t& entry=file?workspace.files[file].entry:definition;
        if(at>=entry.size) return -1;
        if(active!=file) {
          if(current) current->~SdStreamReader();
          current=new(readerStorage) SdStreamReader(entry.sectors,entry.size,scratch.text,1,SdSectorRead{_Card});
          active=file;
        }
        uint8_t b;return current->read(at,&b,1)?b:-2;
      };
      auto open=[&](const char* include,uint32_t line)->int {
        char normalized[sfz::pathCapacity];
        // SFZ includes, including nested includes, use the main SFZ directory.
        if(!sfz::path(base.c_str(),"",include,normalized)) {error.set(line,"Invalid include path",include);return -1;}
        for(unsigned i=0;i<workspace.count;++i)
          if(SfzSourceIndex::equal(workspace.files[i].path.c_str(),normalized)) return int(i);
        if(workspace.count==sfz::Preprocessor::maxFiles) {error.set(line,"Too many included SFZ files");return -1;}
        auto& next=workspace.files[workspace.count];
        if(!resolveEntry(normalized,next.entry) || next.entry.is_dir || next.entry.size>sfz::maxTextBytes) {
          error.set(line,"Cannot open bounded SFZ include",normalized);return -1;
        }
        next.path=normalized;return int(workspace.count++);
      };
      const bool counted=workspace.processor.run(sourceByte,open,[](char){return true;},error);
      if(counted) {
        scratch.expandedSize=workspace.processor.bytes;
        scratch.expanded=static_cast<uint8_t*>(heap_caps_malloc(scratch.expandedSize,MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if(!scratch.expanded) error.set(1,"Cannot allocate expanded SFZ in PSRAM");
        else {
          unsigned written=0;
          workspace.processor.run(sourceByte,open,[&](char c) {
            if(written==scratch.expandedSize) return false;scratch.expanded[written++]=uint8_t(c);return true;
          },error);
          if(!error.message && written!=scratch.expandedSize) error.set(1,"SFZ changed during preprocessing");
        }
      }
      if(current) current->~SdStreamReader();
      if(error.message) {
        ESP_LOGE("SFZ","%s:%lu: %s [%s]",path.c_str(),(unsigned long)error.line,error.message,error.token);return false;
      }
      ESP_LOGI("SFZ","Expanded %u definition files into %lu bytes",workspace.count,(unsigned long)scratch.expandedSize);
    }
  }
  sfz::Document document; document.coreProfile=true;
  unsigned paramCount = 0;
  uint32_t adjustedValues=0;
  sfz::Parameters* parameterTable=scratch.params;
  auto* occupied=reinterpret_cast<uint8_t (*)[16]>(scratch.params+SFZ_MAX_PARAMETERS);
  memset(occupied,0,128*16);
  bool conditional=false;
  uint32_t expanded=0;
  uint16_t keyCounts[128]{};
  auto parameterId = [&](const sfz::Parameters& p) -> unsigned {
    for (unsigned i = 0; i < paramCount; ++i) if (parameterTable[i] == p) return i;
    return paramCount;
  };
  // First pass validates all syntax/opcodes and sizes the retained parameter table.
  {
    SdStreamReader reader(definition.sectors, definition.size, scratch.text, 1, SdSectorRead{_Card});
    auto byte = [&](uint32_t at) -> int {
      if(scratch.expanded) return at<scratch.expandedSize?scratch.expanded[at]:-1;
      if (at >= definition.size) return -1;
      uint8_t b; return reader.read(at, &b, 1) ? b : -2;
    };
    if (!sfz::parse(byte, [&](const sfz::Region& region, const char*, uint32_t line) {
      plan.add(region);
      conditional |= region.selection.conditional();
      for(unsigned key=region.lowKey;key<=region.highKey;++key) {
        ++keyCounts[key]; ++expanded;
        for(unsigned v=region.lowVelocity?region.lowVelocity:1;v<=region.highVelocity;++v) {
          const uint8_t bit=uint8_t(1u<<(v&7));
          conditional|=(occupied[key][v>>3]&bit)!=0;
          occupied[key][v>>3]|=bit;
        }
      }
      if (parameterId(region.params) == paramCount) {
        if (paramCount == SFZ_MAX_PARAMETERS) return error.set(line, "Too many parameter blocks");
        new (&scratch.params[paramCount++]) sfz::Parameters(region.params);
      }
      return true;
    }, error, [&](uint32_t line,const char* opcode,const char* value,float normalized) {
      ++adjustedValues;
      if (adjustedValues<=16)
        ESP_LOGW("SFZ","%s:%lu: %s=%s interpreted as %.8g",path.c_str(),
            (unsigned long)line,opcode,value,normalized);
      else if (adjustedValues==17)
        ESP_LOGW("SFZ","Further value adjustments suppressed for this load");
    }, &document) || !plan.finish(127, error)) {
      ESP_LOGE("SFZ", "%s:%lu: %s [%s]", path.c_str(), (unsigned long)error.line,
        error.message ? error.message : "Import failed", error.token); return false;
    }
  }
  conditional|=plan.count>MAX_VELOCITY_LAYERS;
  if (conditional && expanded > sfz::maxCandidates) {
    ESP_LOGE("SFZ","Layered SFZ exceeds %u expanded key candidates",sfz::maxCandidates);
    return false;
  }
  if (conditional) for (unsigned key=0;key<128;++key) {
    if (keyCounts[key]>sfz::maxCandidatesPerKey) {
      ESP_LOGE("SFZ","Too many conditional candidates on key %u",key); return false;
    }
  }
  _sfzParameters = static_cast<sfz::Parameters*>(heap_caps_malloc(
    paramCount * sizeof(sfz::Parameters), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!_sfzParameters) { ESP_LOGE("SFZ", "Parameter allocation failed"); return false; }
  for (unsigned i = 0; i < paramCount; ++i) new (&_sfzParameters[i]) sfz::Parameters(scratch.params[i]);
  _sfzParameterCount = uint16_t(paramCount);
  // parameterId now reads retained data; release the large bounded sizing scratch.
  heap_caps_free(scratch.params); scratch.params = nullptr;
  parameterTable=_sfzParameters;
  uint16_t nextCandidate[128]{};
  if (conditional) {
    static_assert(sizeof(sfz::Candidate<sample_t>)<=88,"Candidate storage grew");
    _sfzCandidateCount=uint16_t(expanded);
    _sfzCandidates=static_cast<sfz::Candidate<sample_t>*>(heap_caps_malloc(
        size_t(_sfzCandidateCount)*sizeof(*_sfzCandidates),MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    const unsigned sourceReserve=plan.regions<SFZ_MAX_SOURCES?unsigned(plan.regions):SFZ_MAX_SOURCES;
    if (!_sfzCandidates || !sfzReserve(_sampleSources,sourceReserve)) {
      ESP_LOGE("SFZ","Conditional candidate/source allocation failed"); return false;
    }
    for (unsigned key=0;key<128;++key) {
      _sfzKeyOffsets[key+1]=_sfzKeyOffsets[key]+keyCounts[key];
      nextCandidate[key]=_sfzKeyOffsets[key];
    }
    _sfzRandom=micros() ^ 0x9e3779b9u;
  }
  uint32_t rejected = 0, extents = 0;
  auto retainSource = [&](entry_t& entry,const char* label,uint32_t line,unsigned& id) -> bool {
    if(entry.is_dir || entry.sectors.empty()) return error.set(line,"Sample is not a readable file",label);
    id=0;
    for(;id<_sampleSources.size();++id) {
      const sample_source_t& source=_sampleSources[id];
      if(source.size==entry.size && !source.sectors.empty() &&
          source.sectors[0].first==entry.sectors[0].first) return true;
    }
    if(id>=SFZ_MAX_SOURCES || entry.sectors.size()>SFZ_MAX_EXTENTS-extents)
      return error.set(line,"WAV source/extent limit exceeded");
    sample_source_t source; source.size=entry.size;
    parseWavHeader(&entry,source);
    if(!source.channels || !source.bit_depth) return error.set(line,"Unsupported WAV",label);
    extents+=unsigned(entry.sectors.size());
    source.sectors=std::move(entry.sectors);
    if(!sfzReserve(_sampleSources,unsigned(id+1))) return error.set(line,"Insufficient source metadata RAM");
    _sampleSources.push_back(std::move(source));
    return true;
  };
  SfzSourceIndex index;
  const unsigned sourceCapacity=plan.regions<SFZ_MAX_SOURCES?unsigned(plan.regions):SFZ_MAX_SOURCES;
  const bool indexed=index.allocate(sourceCapacity);
  uint32_t directoryScans=0,directoryEntries=0;
  if(indexed) {
    // Collect only referenced paths, then list each parent once. This extra
    // sequential text pass replaces repeated root/filename/FAT-chain walks.
    SdStreamReader reader(definition.sectors,definition.size,scratch.text,1,SdSectorRead{_Card});
    auto byte=[&](uint32_t at)->int {
      if(scratch.expanded) return at<scratch.expandedSize?scratch.expanded[at]:-1;
      if(at>=definition.size) return -1;
      uint8_t b; return reader.read(at,&b,1)?b:-2;
    };
    sfz::Document passDocument; passDocument.coreProfile=true;
    bool prepared=sfz::parse(byte,[&](const sfz::Region& region,const char* prefix,uint32_t line) {
      char resolved[sfz::pathCapacity];
      if(!sfz::path(base.c_str(),prefix,region.sample,resolved))
        return error.set(line,"Invalid or overlong sample path",region.sample);
      return index.add(resolved,line) || error.set(line,"WAV source limit exceeded");
    },error,sfz::IgnoreAdjustment{},&passDocument);
    for(unsigned i=0;prepared && i<index.count;++i) {
      if(index.items[i].source!=UINT16_MAX) continue;
      char parent[sfz::pathCapacity];
      memcpy(parent,index.items[i].path,strlen(index.items[i].path)+1);
      char* slash=strrchr(parent,'/');
      if(slash) *slash=0; else parent[0]=0;
      if(!parent[0]) _Card->setCurrentDir("/");
      else {
        entry_t dir;
        if(!resolveEntry(parent,dir) || !dir.is_dir) {
          prepared=error.set(index.items[i].line,"Sample directory not found",parent); break;
        }
        _Card->setCurrentDir(dir.name);
      }
      ++directoryScans; _Card->rewindDir();
      for(;;) {
        entry_t* entry=_Card->nextEntry();
        if(!entry || entry->is_end) break;
        ++directoryEntries;
        if(entry->is_dir) continue;
        char full[sfz::pathCapacity];
        if(!sfz::path(parent,"",entry->name.c_str(),full)) continue;
        auto* wanted=index.find(full);
        if(!wanted || wanted->source!=UINT16_MAX) continue;
        unsigned id;
        if(!retainSource(*entry,full,wanted->line,id)) {prepared=false;break;}
        wanted->source=uint16_t(id);
      }
      if(prepared) for(unsigned j=0;j<index.count;++j) {
        if(index.items[j].source==UINT16_MAX && SfzSourceIndex::inDirectory(index.items[j].path,parent)) {
          prepared=error.set(index.items[j].line,"Sample not found",index.items[j].path); break;
        }
      }
    }
    if(!prepared) {
      ESP_LOGE("SFZ","%s:%lu: %s [%s]",path.c_str(),(unsigned long)error.line,
          error.message?error.message:"Source indexing failed",error.token);
      return false;
    }
  } else {
    ESP_LOGW("SFZ","Temporary source index unavailable; using direct path lookup");
  }
  bool success;
  {
    SdStreamReader reader(definition.sectors, definition.size, scratch.text, 1, SdSectorRead{_Card});
    auto byte = [&](uint32_t at) -> int {
      if(scratch.expanded) return at<scratch.expandedSize?scratch.expanded[at]:-1;
      if (at >= definition.size) return -1;
      uint8_t b; return reader.read(at, &b, 1) ? b : -2;
    };
    sfz::Document passDocument; passDocument.coreProfile=true;
    success = sfz::parse(byte, [&](const sfz::Region& region, const char* prefix, uint32_t line) {
      char resolved[sfz::pathCapacity];
      if (!sfz::path(base.c_str(), prefix, region.sample, resolved))
        return error.set(line, "Invalid or overlong sample path", region.sample);
      unsigned id=0;
      if(indexed) {
        auto* found=index.find(resolved);
        if(!found || found->source==UINT16_MAX) return error.set(line,"Sample not indexed",region.sample);
        id=found->source;
      } else {
        entry_t entry;
        if(!resolveEntry(resolved,entry)) return error.set(line,"Sample not found",region.sample);
        if(!retainSource(entry,region.sample,line,id)) return false;
      }
      if (conditional) {
        for(unsigned key=region.lowKey;key<=region.highKey;++key) {
          auto* candidate=new (&_sfzCandidates[nextCandidate[key]++]) sfz::Candidate<sample_t>();
          candidate->selection=region.selection;
          candidate->selection.key=uint8_t(key);
          candidate->selection.lowVelocity=region.lowVelocity;
          candidate->selection.highVelocity=region.highVelocity;
          sfz::Region fixed=region; fixed.lowKey=fixed.highKey=uint8_t(key);
          if(!sfz::compileFixed(fixed,_sampleSources[id],uint16_t(id),uint16_t(parameterId(region.params)),
              candidate->mapping,float(SAMPLE_RATE),MAX_PLAYBACK_SPEED,rejected,error,line)) return false;
        }
        return true;
      }
      return sfz::compile(region, _sampleSources[id], uint16_t(id), uint16_t(parameterId(region.params)),
        plan, _sampleMap, float(SAMPLE_RATE), MAX_PLAYBACK_SPEED, rejected, error, line);
    }, error,sfz::IgnoreAdjustment{},&passDocument);
  }
  if (!success) {
    ESP_LOGE("SFZ", "%s:%lu: %s [%s]", path.c_str(), (unsigned long)error.line,
      error.message ? error.message : "Import failed", error.token);
    return false; // caller resetSamples() releases all partially compiled state
  }
  unsigned playable = 0;
  const unsigned cells=conditional ? _sfzCandidateCount : 128u*plan.count;
  for (unsigned index=0;index<cells;++index) {
    sample_t& cell = conditional ? _sfzCandidates[index].mapping : _sampleMap[index/plan.count][index%plan.count];
    if (cell.source == INVALID_SAMPLE_SOURCE) continue;
    if (!isfinite(cell.speed) || cell.speed < 0.001f || cell.speed > MAX_PLAYBACK_SPEED) {
      ESP_LOGW("SFZ", "Unsupported speed: mapping=%u speed=%.4f; left unmapped",index,cell.speed);
      cell = sample_t{};
    } else ++playable;
  }
  if (!playable) { ESP_LOGE("SFZ", "No playable mappings"); return false; }
  _sfzInstrument = true; _normalized = false;
  _veloLayers = conditional?1:plan.count; _veloCurve = VC_CUSTOM;
  memcpy(_veloMap, plan.column, sizeof(_veloMap));
  memset(_groups, 255, sizeof(_groups));
  _title = _currentFolder.c_str();
  _sfzControls=document;
  if(document.reduced) {
    _title="[core] "; _title+=_currentFolder.c_str();
    ESP_LOGW("SFZ","CORE profile: omitted %lu release/noise/resonance regions; optional piano CC20..24 sounds and custom pedal curves unavailable; standard CC64 sustain",
        (unsigned long)document.omittedRegions);
  }
  if (adjustedValues) ESP_LOGI("SFZ","Compatibility value adjustments=%lu",(unsigned long)adjustedValues);
  ESP_LOGI("SFZ","load_us=%lu index=%u directories=%lu entries=%lu",
      (unsigned long)(micros()-loadBegan),unsigned(indexed),(unsigned long)directoryScans,
      (unsigned long)directoryEntries);
  if (conditional) ESP_LOGI("SFZ","conditional=%u candidate_bytes=%u PSRAM, per-key cap=%u layers=%u same_note_cap=%u",
      unsigned(_sfzCandidateCount),unsigned(_sfzCandidateCount*sizeof(*_sfzCandidates)),
      sfz::maxCandidatesPerKey,sfz::maxLayers,unsigned(SFZ_MAX_SAME_NOTES));
  ESP_LOGI("SFZ", "regions=%lu sources=%u extents=%lu parameters=%u map=%u bytes rejected-key-regions=%lu",
    (unsigned long)plan.regions, unsigned(_sampleSources.size()), (unsigned long)extents,
    paramCount, unsigned(sizeof(_sampleMap)), (unsigned long)rejected);
  return true;
}
