#include "ReduceNoiseJob.h"
#include "render/ReduceNoiseFrames.h"
#include <QFutureWatcher>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <atomic>
#include <optional>
#include <stdexcept>
#include <vector>

namespace compositor::ui {
namespace {
// The content has to stay put this long before a computation of a few seconds begins.
constexpr int settleMilliseconds=150;
struct Target {
    const void* owner{};
    Document document;
    std::vector<noise::Key> keys;
    std::shared_ptr<std::atomic_bool> cancelled=std::make_shared<std::atomic_bool>(false);
};
}
struct ReduceNoiseJob::Impl {
    Receiver receiver;
    std::optional<Target> waiting,running;
    // Content that failed is reported once and not retried until it changes.
    std::vector<noise::Key> failed;
    bool stopped{};
    QTimer settle;
    QFutureWatcher<QString> watcher;
    void report(const void* owner,State state,const QString& error={}){if(receiver)receiver(owner,state,error);}
};
ReduceNoiseJob::ReduceNoiseJob(Receiver receiver,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>()){
    if(!receiver)throw std::invalid_argument("Reduce Noise job requires a receiver");
    setObjectName("reduceNoiseJob");impl_->receiver=std::move(receiver);
    impl_->settle.setSingleShot(true);impl_->settle.setInterval(settleMilliseconds);
    connect(&impl_->settle,&QTimer::timeout,this,[this]{start();});
    connect(&impl_->watcher,&QFutureWatcher<QString>::finished,this,[this]{
        if(impl_->stopped||!impl_->running)return;
        const auto error=impl_->watcher.result();
        auto done=std::move(*impl_->running);impl_->running.reset();
        if(done.cancelled->load())impl_->report(done.owner,State::Cancelled);
        else if(!error.isEmpty()){impl_->failed=std::move(done.keys);impl_->report(done.owner,State::Failed,error);}
        else impl_->report(done.owner,State::Finished);
        if(impl_->waiting&&!impl_->settle.isActive())start();
    });
}
ReduceNoiseJob::~ReduceNoiseJob(){shutdown();}
bool ReduceNoiseJob::busy() const{return impl_->waiting||impl_->running;}
void ReduceNoiseJob::request(const void* owner,const Document& document){
    if(impl_->stopped||!owner)return;
    auto keys=noise::missing(document);
    if(keys.empty()){cancel(owner);return;}
    if(keys==impl_->failed)return;
    if(impl_->waiting&&impl_->waiting->keys==keys)return;
    if(impl_->running&&!impl_->running->cancelled->load()&&impl_->running->keys==keys){impl_->waiting.reset();impl_->settle.stop();return;}
    if(impl_->running)impl_->running->cancelled->store(true);
    impl_->waiting=Target{owner,document,std::move(keys)};
    impl_->settle.start();
}
void ReduceNoiseJob::cancel(const void* owner){
    if(impl_->waiting&&impl_->waiting->owner==owner){impl_->waiting.reset();impl_->settle.stop();}
    if(impl_->running&&impl_->running->owner==owner)impl_->running->cancelled->store(true);
}
void ReduceNoiseJob::start(){
    if(impl_->stopped||impl_->running||!impl_->waiting)return;
    impl_->running=std::move(*impl_->waiting);impl_->waiting.reset();
    impl_->report(impl_->running->owner,State::Started);
    impl_->watcher.setFuture(QtConcurrent::run([document=impl_->running->document,cancelled=impl_->running->cancelled]{
        try{noise::compute(document,[cancelled]{return cancelled->load();});}
        catch(const std::exception& error){return QString::fromUtf8(error.what());}
        return QString();
    }));
}
void ReduceNoiseJob::shutdown(){
    if(impl_->stopped)return;
    impl_->stopped=true;impl_->settle.stop();impl_->waiting.reset();
    if(impl_->running)impl_->running->cancelled->store(true);
    disconnect(&impl_->watcher,nullptr,this,nullptr);
    impl_->watcher.waitForFinished();
    impl_->running.reset();
}
}
