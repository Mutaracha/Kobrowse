#ifndef KOBROWSE_OPERATION_CANCEL_H
#define KOBROWSE_OPERATION_CANCEL_H

#include <atomic>

// One token per operation. Once publication starts, a late tap cannot turn a
// committed result into a cancellation. No Qt object is accessed from here.
class OperationCancel {
public:
    enum State { Running, Requested, Publishing, Finished };
    OperationCancel() : state_(Running) {}
    bool request() {
        State expected = Running;
        return state_.compare_exchange_strong(expected, Requested);
    }
    bool requested() const { return state_.load() == Requested; }
    bool beginPublication() {
        State expected = Running;
        return state_.compare_exchange_strong(expected, Publishing);
    }
    void finish() { state_.store(Finished); }
    State state() const { return state_.load(); }
private:
    std::atomic<State> state_;
};
#endif
