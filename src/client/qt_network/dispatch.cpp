module;
#include <QCoreApplication>
#include <QEvent>
#include <QMutex>
#include <QWaitCondition>
module ncrequest;
import :client.qt_network.dispatch;
using namespace rstd::prelude;
namespace ncrequest::client::qt_network
{
struct DispatchFields {
    QObject*       target {};
    usize          posts {}, next { 1 };
    bool           closed {}, pending {};
    Vec<usize>     ready;
};
struct DispatchState {
    mutable QMutex         gate;
    mutable QWaitCondition posting;
    mutable DispatchFields fields;
};
auto dispatch_type() -> QEvent::Type {
    static auto type = QEvent::Type(QEvent::registerEventType());
    return type;
}
void close_dispatch(const Arc<DispatchState>& state) {
    QMutexLocker lock(&state->gate);
    auto&        fields = state->fields;
    fields.closed       = true;
    fields.target       = nullptr;
    while (fields.posts != usize()) state->posting.wait(&state->gate);
    fields.ready.clear();
}
class DispatchObject : public QObject {
    Arc<DispatchState>         state_;
    Callback<void(Vec<usize>)> advance_;
    Callback<void()>           release_;

public:
    DispatchObject(QObject* parent, Arc<DispatchState> state, Callback<void(Vec<usize>)> advance,
                   Callback<void()> release)
        : QObject(parent),
          state_(rstd::move(state)),
          advance_(rstd::move(advance)),
          release_(rstd::move(release)) {}
    ~DispatchObject() {
        close_dispatch(state_);
        if (release_) release_();
    }
    bool event(QEvent* event) override {
        if (event->type() != dispatch_type()) return QObject::event(event);
        Vec<usize> ready;
        bool       closed;
        {
            QMutexLocker lock(&state_->gate);
            auto&        fields = state_->fields;
            fields.pending      = false;
            ready               = rstd::move(fields.ready);
            closed              = fields.closed;
        }
        if (! closed) advance_(rstd::move(ready));
        return true;
    }
};
Dispatch::Dispatch(Dispatch&&) noexcept                    = default;
auto Dispatch::operator=(Dispatch&&) noexcept -> Dispatch& = default;
Dispatch::~Dispatch()                                      = default;
Dispatch::Dispatch(): state_(Arc<DispatchState>::make()) {}
Dispatch::Dispatch(Arc<DispatchState> state, usize id): state_(rstd::move(state)), id_(id) {}
auto Dispatch::clone() const -> Dispatch { return Dispatch(state_.clone(), id_); }
auto Dispatch::operation() const -> Dispatch {
    QMutexLocker lock(&state_->gate);
    return Dispatch(state_.clone(), state_->fields.next++);
}
void Dispatch::notify() const {
    QObject* target {};
    {
        QMutexLocker lock(&state_->gate);
        auto&        fields = state_->fields;
        if (fields.closed) return;
        bool exists = false;
        for (auto id : fields.ready) exists = exists || id == id_;
        if (! exists) fields.ready.push(usize(id_));
        if (fields.target && ! fields.pending) {
            fields.pending = true;
            target         = fields.target;
            ++fields.posts;
        }
    }
    if (! target) return;
    QCoreApplication::postEvent(target, new QEvent(dispatch_type()));
    {
        QMutexLocker lock(&state_->gate);
        --state_->fields.posts;
        state_->posting.wakeAll();
    }
}
void Dispatch::bind(QObject* owner, Callback<void(Vec<usize>)> advance,
                    Callback<void()> release) const {
    auto* target =
        new DispatchObject(owner, state_.clone(), rstd::move(advance), rstd::move(release));
    {
        QMutexLocker lock(&state_->gate);
        if (! state_->fields.closed) state_->fields.target = target;
    }
    notify();
}
void Dispatch::close() const { close_dispatch(state_); }
} // namespace ncrequest::client::qt_network
