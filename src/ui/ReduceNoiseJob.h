#pragma once
#include "core/Document.h"
#include <QObject>
#include <QString>
#include <functional>
#include <memory>

namespace compositor::ui {
// Makes the Reduce Noise pictures that interactive renders are missing, one document at a time on a
// worker. A request waits for the content to settle; pan and zoom repeat it and change nothing.
class ReduceNoiseJob final:public QObject {
public:
    enum class State { Started, Finished, Cancelled, Failed };
    using Receiver=std::function<void(const void* owner,State,const QString& error)>;
    ReduceNoiseJob(Receiver receiver,QObject* parent);
    ~ReduceNoiseJob() override;
    // The document an owner currently shows. Work for content it no longer shows is cancelled.
    void request(const void* owner,const Document& document);
    void cancel(const void* owner);
    void shutdown();
    // True while work is waiting or running.
    bool busy() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    void start();
};
}
