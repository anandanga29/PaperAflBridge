#pragma once
// One relay per plugin lifetime, created by its normal owner outside DllMain.
// The AFL callback enqueues only; a separate worker talks to the signal pipe.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "PaperSignalMessage.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <utility>

namespace paper_signal {
class Relay {
public:
    using Log = std::function<void(const std::string&)>;
    explicit Relay(Log log = {}, std::wstring pipeName=L"AmiBrokerPaperTrading-v1-signals")
      :path_(L"\\\\.\\pipe\\"+pipeName),log_(std::move(log)),worker_([this]{Run();}){}
    Relay(const Relay&)=delete; Relay& operator=(const Relay&)=delete;
    ~Relay(){Stop();}
    // true means queued, pending, or already replied to; NOT a fill. The .NET journal is authoritative.
    bool Enqueue(const Signal& signal) {
        try {
            auto message=Encode(signal);
            auto key=Identity(signal);
            std::lock_guard<std::mutex> lock(mutex_);
            if(stopping_.load()) return false;
            const auto now=std::chrono::steady_clock::now();
            for(auto i=completed_.begin(); i!=completed_.end();) {
                if(now-i->second>std::chrono::minutes(20)) i=completed_.erase(i);
                else ++i;
            }
            // A repeat evaluation is harmless. The .NET database still owns
            // durable idempotency and is the authoritative signal journal.
            if(pending_.count(key)||completed_.count(key)) return true;
            if(queue_.size()>=256) return false;
            pending_.insert(key);
            try {
                queue_.push_back({std::move(message),key,now});
            } catch (...) {
                pending_.erase(key);
                throw;
            }
            wake_.notify_one();
            return true;
        } catch (...) {return false;}
    }
    // Call from plugin shutdown owner only, never from the Relay callback.
    void Stop() noexcept {
        // Publish the wait predicate under its mutex; avoid a lost wake-up
        // if shutdown happens while the relay is entering its idle wait.
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_.store(true);
        }
        wake_.notify_all();
        if(worker_.joinable()&&worker_.get_id()!=std::this_thread::get_id())worker_.join();
    }
private:
    struct Pending {std::string json,key;std::chrono::steady_clock::time_point queued;};
    struct Handle {
        HANDLE h=INVALID_HANDLE_VALUE;
        ~Handle(){if(h!=INVALID_HANDLE_VALUE&&h!=nullptr)CloseHandle(h);}
        Handle()=default;Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
    };
    std::wstring path_;Log log_;std::atomic<bool> stopping_{false};
    std::mutex mutex_;std::condition_variable wake_;std::deque<Pending> queue_;
    std::unordered_set<std::string> pending_;
    std::unordered_map<std::string,std::chrono::steady_clock::time_point> completed_;
    std::thread worker_;
    void Report(const std::string& text) noexcept {try{if(log_)log_(text);}catch(...){}}
    bool Transfer(HANDLE pipe,bool write,void* data,DWORD size,DWORD& done) {
        Handle event;event.h=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!event.h)return false;
        OVERLAPPED op{};op.hEvent=event.h;
        BOOL immediate=write?WriteFile(pipe,data,size,&done,&op):ReadFile(pipe,data,size,&done,&op);
        if(immediate)return done!=0;
        if(GetLastError()!=ERROR_IO_PENDING)return false;
        if(WaitForSingleObject(event.h,1500)!=WAIT_OBJECT_0){
            CancelIoEx(pipe,&op);GetOverlappedResult(pipe,&op,&done,TRUE);return false;
        }
        return GetOverlappedResult(pipe,&op,&done,FALSE)&&done!=0;
    }
    bool Send(const std::string& json,std::string& response) {
        Handle pipe;pipe.h=CreateFileW(path_.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,
            OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(pipe.h==INVALID_HANDLE_VALUE){WaitNamedPipeW(path_.c_str(),250);return false;}
        auto line=json+"\n";
        for(std::size_t pos=0;pos<line.size();) {
            DWORD count=0;
            if(stopping_.load()||!Transfer(pipe.h,true,line.data()+pos,static_cast<DWORD>(line.size()-pos),count))return false;
            pos+=count;
        }
        response.clear();
        char buffer[1024]{};
        while(!stopping_.load()&&response.size()<8192) {
            DWORD count=0;if(!Transfer(pipe.h,false,buffer,sizeof(buffer),count))return false;
            response.append(buffer,count);
            auto end=response.find('\n');
            if(end!=std::string::npos){response.resize(end);return true;}
        }
        return false;
    }
    void Run() noexcept {
        using namespace std::chrono;
        while(!stopping_.load()) {
            try {
                Pending item;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    wake_.wait(lock,[this]{return stopping_.load()||!queue_.empty();});
                    if(stopping_.load())break;
                    item=std::move(queue_.front());queue_.pop_front();
                }
                bool received=false;
                try {
                    for(int attempt=0;attempt<3&&!stopping_.load()&&steady_clock::now()-item.queued<seconds(10);++attempt){
                        std::string response;
                        if(Send(item.json,response)){
                            // SignalPipeWorker writes a compact JSON result whose
                            // initial property is ok. Both a receipt and a
                            // definite validation error are terminal replies.
                            received=response.rfind("{\"ok\":true,",0)==0 ||
                                     response.rfind("{\"ok\":false,",0)==0;
                            Report("Paper signal server reply: "+response);
                            if(received) break;
                        }
                        std::unique_lock<std::mutex> lock(mutex_);
                        wake_.wait_for(lock,milliseconds(250),[this]{return stopping_.load();});
                    }
                } catch (...) { Report("Paper signal relay transport failure."); }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    pending_.erase(item.key);
                    if(received) {
                        if(completed_.size()>=4096) completed_.erase(completed_.begin());
                        completed_[item.key]=steady_clock::now();
                    }
                }
                if(!received&&!stopping_.load())Report("Paper signal delivery unconfirmed; next recent scan may retry.");
            }catch(const std::exception& ex){Report(ex.what());}
            catch(...){Report("Paper signal relay failure.");}
        }
    }
};
}
