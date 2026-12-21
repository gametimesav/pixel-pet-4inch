#pragma once
// Pixel Pet: optional, read-only question packs; all card I/O runs off the UI task.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <atomic>
#include <cerrno>
#ifndef PIXEL_SD_HOST_TEST
#include "driver/spi_master.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#endif
namespace pixel_sd {
struct Record { char question[96], correct[20], wrong1[20], wrong2[20], hint[50], solution[50]; };
static_assert(sizeof(Record)==256, "Question pack format mismatch");
struct Pick { int key=-1; long index=-1; };
inline Pick previous[19], review[19], current[19]; // Main task only.
inline bool valid_field(const char *s, size_t n, bool multiline) {
  if (!s[0]) return false;
  for(size_t i=0;i<n;i++) {
    unsigned char c=s[i];
    if(!c) return true;
    if ((c<32 || c>126) && !(multiline && c=='\n')) return false;
  }
  return false;
}
inline bool valid(const Record &r) {
  return valid_field(r.question,sizeof(r.question),true) && valid_field(r.correct,sizeof(r.correct),false) &&
    valid_field(r.wrong1,sizeof(r.wrong1),false) && valid_field(r.wrong2,sizeof(r.wrong2),false) &&
    valid_field(r.hint,sizeof(r.hint),true) && valid_field(r.solution,sizeof(r.solution),true) &&
    strcmp(r.correct,r.wrong1) && strcmp(r.correct,r.wrong2) && strcmp(r.wrong1,r.wrong2);
}
inline bool valid_key(int mode,int grade,int level) {
  return mode>=0 && mode<19 && mode!=4 && grade>=0 && grade<=5 &&
    (level==1 || level==2 || level==4);
}
struct Request {
  int mode=-1, grade=-1, level=-1;
  uint32_t random=0, epoch=0;
  Pick old{}, retry{};
};
struct Response {
  Request req{};
  Record record{};
  Pick pick{};
  bool ok=false, fatal=false, used_review=false, retryable=false;
};
// Pure selection: no shared state is modified by the worker.
inline bool read_group(const char *root,const Request &q,int level,Response &out) {
  if(!valid_key(q.mode,q.grade,level)) return false;
  char path[96]; snprintf(path,sizeof(path),"%s/PIXEL/P%02d%d%d.BIN",root,q.mode,q.grade,level);
  FILE *f=fopen(path,"rb");
  if(!f) {
    // An absent level is expected on many subjects. Other FS errors are
    // transient/diagnostic and must not poison the matching cache forever.
    if(errno!=ENOENT) out.retryable=true;
    return false;
  }
  bool ok=false;
  if(fseek(f,0,SEEK_END)==0) {
    long bytes=ftell(f); long count=bytes/long(sizeof(Record));
    if(bytes<0) out.retryable=true;
    if(bytes>0 && bytes%long(sizeof(Record))==0 && count<=100000) {
      int key=q.grade*10+level;
      long n=q.random%count;
      const bool retry=q.retry.key==key && q.retry.index>=0 && q.retry.index<count;
      if(retry) n=q.retry.index;
      else if(count>1 && q.old.key==key && q.old.index==n) n=(n+1)%count;
      for(int i=0;i<3 && i<count;i++,n=(n+1)%count) {
        if(fseek(f,n*long(sizeof(Record)),SEEK_SET)!=0) {out.retryable=true; break;}
        if(fread(&out.record,sizeof(Record),1,f)!=1) {out.retryable=true; break;}
        if(valid(out.record)) {
          out.pick=Pick{key,n}; out.used_review=retry && n==q.retry.index; ok=true; break;
        }
      }
    }
  } else out.retryable=true;
  fclose(f); return ok;
}
inline void read_pack(const char *root,const Request &q,Response &out) {
  out.req=q;
  out.ok=read_group(root,q,q.level,out);
  const int fallback[]={2,1,4};
  if(!out.ok) for(int l:fallback) if(l!=q.level && read_group(root,q,l,out)) {out.ok=true;break;}
}
// Mailbox ownership: main writes pending only in Idle; worker reads while
// Working and publishes result with release. Main copies only after acquire.
enum State : uint32_t { Idle, Working, Ready };
inline std::atomic<uint32_t> state{Idle};
inline Request pending{};
inline Response result{};
inline Response cache{}; // Main task only.
inline bool cache_valid=false, unavailable=false, attempted=false, pending_request=false;
inline uint32_t epoch=0;
inline bool busy() { return state.load(std::memory_order_acquire)==Working; }
inline void harvest() {
  if(state.load(std::memory_order_acquire)!=Ready) return;
  const Response r=result;
  state.store(Idle,std::memory_order_release);
  if(r.fatal) {unavailable=true;cache_valid=false;pending_request=false;return;}
  if(r.req.epoch==epoch) {cache=r;cache_valid=true;}
}
inline void invalidate() { ++epoch;cache_valid=false;pending_request=false; }
inline void missed(int mode) {
  if(mode>=0 && mode<19 && current[mode].index>=0) {
    review[mode]=current[mode]; invalidate();
  }
}
inline void clear_review() {
  for(int i=0;i<19;i++) {previous[i]=Pick{};review[i]=Pick{};current[i]=Pick{};}
  invalidate();
}
#ifndef PIXEL_SD_HOST_TEST
// The firmware's native SPI component owns SPI3 from boot. Do not create or
// tear down a hardware bus while the display controller is already running.
// Card and VFS stay mounted until reboot; one worker at a time opens files rb.
inline sdmmc_card_t *mounted_card=nullptr; // Worker-only, published with mailbox.
inline void read_card(const Request &q,Response &out) {
  out.req=q;
  if(mounted_card==nullptr) {
    ESP_LOGI("pixel_sd","Mounting card on preinitialized SPI3");
    sdmmc_host_t host=SDSPI_HOST_DEFAULT(); host.slot=SPI3_HOST; host.max_freq_khz=4000;
    sdspi_device_config_t dev=SDSPI_DEVICE_CONFIG_DEFAULT();dev.host_id=SPI3_HOST;dev.gpio_cs=GPIO_NUM_5;
    esp_vfs_fat_sdmmc_mount_config_t cfg={};cfg.format_if_mount_failed=false;cfg.max_files=1;
    sdmmc_card_t *card=nullptr;
    const esp_err_t err=esp_vfs_fat_sdspi_mount("/psd",&host,&dev,&cfg,&card);
    if(err!=ESP_OK || card==nullptr) {
      out.fatal=true;
      ESP_LOGW("pixel_sd","SD unavailable (%s); built-in questions until reboot",esp_err_to_name(err));
      return;
    }
    mounted_card=card;
    const uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    ESP_LOGI("pixel_sd","SD mounted for session; internal8 free=%lu largest=%lu",
             (unsigned long)heap_caps_get_free_size(caps),(unsigned long)heap_caps_get_largest_free_block(caps));
  }
  read_pack("/psd",q,out);
  // Close individual files in read_group(), but keep SD/VFS/SPI3 allocated.
  // No bus or card teardown during normal UI operation. Power off to remove SD.
  ESP_LOGI("pixel_sd","Prefetch mode=%d grade=%d requested_level=%d result=%s actual_key=%d record=%ld",
           q.mode,q.grade,q.level,out.ok?"SD ready":out.retryable?"I/O retry":"no valid file/record",out.pick.key,out.pick.index);
}
inline void worker(void *) {
  // Copy the request before doing I/O. Never touch LVGL, globals or ESPHome scripts.
  const Request q=pending;
  Response r{};read_card(q,r);
  ESP_LOGD("pixel_sd","Worker stack remaining=%lu bytes",(unsigned long)uxTaskGetStackHighWaterMark(nullptr));
  result=r;
  state.store(Ready,std::memory_order_release);
  vTaskDelete(nullptr);
}
inline bool launch() {
  const uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
  if(heap_caps_get_free_size(caps)<40000 || heap_caps_get_largest_free_block(caps)<20000) {
    ESP_LOGD("pixel_sd","Reader deferred: internal heap=%lu largest=%lu",
             (unsigned long)heap_caps_get_free_size(caps),(unsigned long)heap_caps_get_largest_free_block(caps));return false;
  }
  if(xTaskCreate(worker,"pixel_sd",8192,nullptr,tskIDLE_PRIORITY+1,nullptr)!=pdPASS) {
    ESP_LOGW("pixel_sd","Could not create reader; retry on next pump");return false;
  }
  return true;
}
#else
// Tests control when the simulated I/O completes; the game never waits for it.
inline bool launch_ok=true;
inline bool launch() {return launch_ok;}
inline void test_complete(const char *root,bool fatal=false) {
  Response r{};r.req=pending;
  if(fatal) r.fatal=true; else read_pack(root,pending,r);
  result=r;state.store(Ready,std::memory_order_release);
}
#endif
inline bool matches(const Request &q,int mode,int grade,int level) {
  return q.mode==mode && q.grade==grade && q.level==level && q.epoch==epoch;
}
// Only the most recent pending request is retained; no unbounded queue.
inline Request desired{};
inline void enqueue(int mode,int grade,int level,uint32_t random) {
  if(!valid_key(mode,grade,level) || unavailable) return;
  attempted=true;pending_request=true;
  desired=Request{mode,grade,level,random,epoch,previous[mode],review[mode]};
}
inline void pump(bool allow_io=true) {
  harvest();
  if(!allow_io || unavailable || !pending_request || state.load(std::memory_order_acquire)!=Idle) return;
  if(cache_valid && matches(cache.req,desired.mode,desired.grade,desired.level)) {pending_request=false;return;}
  pending=desired;
  // Refresh selection snapshots just before launch.
  pending.old=previous[pending.mode];pending.retry=review[pending.mode];
  state.store(Working,std::memory_order_release);
  pending_request=false;
  if(!launch()) {
    state.store(Idle,std::memory_order_release);
    // Retain the most recent request, so the next 1-second tick can retry
    // once TLS/OTA or other memory pressure has cleared.
    pending_request=true;
  }
}
inline void startup(int grade,int level,uint32_t random,bool allow_io=true) {
  harvest();
  if(!allow_io || attempted || unavailable) return;
  enqueue(0,grade,level,random);
  pump(allow_io);
}
enum class ReadStatus : uint8_t { Pending, Available, Missing, Unavailable, Unsupported, Disabled };
inline const char *status_name(ReadStatus status) {
  switch(status) {
    case ReadStatus::Pending: return "pending";
    case ReadStatus::Available: return "ready";
    case ReadStatus::Missing: return "no valid file/record";
    case ReadStatus::Unavailable: return "SD unavailable";
    case ReadStatus::Unsupported: return "built-in only subject";
    case ReadStatus::Disabled: return "SD disabled";
    default: return "unknown";
  }
}
// Main task only. Poll the mailbox without consuming its record, while the
// UI yields between checks. A pending or low-heap read isn't a missing bank.
inline ReadStatus prepare(int mode,int grade,int level,uint32_t random,bool allow_io=true) {
  if(!valid_key(mode,grade,level)) return ReadStatus::Unsupported;
  harvest();
  if(unavailable) return ReadStatus::Unavailable;
  if(cache_valid && matches(cache.req,mode,grade,level)) {
    if(cache.ok) return ReadStatus::Available;
    if(!cache.retryable) {pending_request=false;return ReadStatus::Missing;}
    // Do not permanently cache a temporary media/read error. Defer retry
    // to the periodic pump (not every 100ms of UI polling).
    cache_valid=false;
    enqueue(mode,grade,level,random);
    return ReadStatus::Pending;
  }
  if(state.load(std::memory_order_acquire)==Working && matches(pending,mode,grade,level)) {
    pending_request=false; // latest request is already in flight
    return ReadStatus::Pending;
  }
  if(pending_request && matches(desired,mode,grade,level)) return ReadStatus::Pending;
  cache_valid=false;
  enqueue(mode,grade,level,random);
  pump(allow_io);
  return ReadStatus::Pending;
}
// Only take a completed matching record. No card I/O in this task.
inline bool take(int mode,int grade,int level,uint32_t random,Record &out,bool allow_io=true) {
  if(!valid_key(mode,grade,level)) return false;
  current[mode]=Pick{};
  harvest();
  if(unavailable || !cache_valid || !matches(cache.req,mode,grade,level) || !cache.ok) return false;
  out=cache.record;
  current[mode]=previous[mode]=cache.pick;
  if(cache.used_review && review[mode].key==cache.pick.key && review[mode].index==cache.pick.index) review[mode]=Pick{};
  cache_valid=false;
  enqueue(mode,grade,level,random);
  pump(allow_io);
  return true;
}
inline bool load(int mode,int grade,int level,uint32_t random,Record &out,bool allow_io=true) {
  if(prepare(mode,grade,level,random,allow_io)!=ReadStatus::Available) {
    if(valid_key(mode,grade,level)) current[mode]=Pick{};
    return false;
  }
  return take(mode,grade,level,random,out,allow_io);
}
}
