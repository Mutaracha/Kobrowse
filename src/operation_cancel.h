#ifndef KOBROWSE_OPERATION_CANCEL_H
#define KOBROWSE_OPERATION_CANCEL_H

#include <atomic>

// One token per batch. Publication of an item is not interruptible. A request
// during publication is remembered for the next item, never applied halfway
// through the current rename. No Qt object is accessed from here.
class OperationCancel {
public:
    enum State { Running, Requested, Publishing, PublishingRequested, Finished };
    OperationCancel() : state_(Running) {}
    bool request() {
        State expected = state_.load();
        for (;;) {
            State desired;
            if (expected == Running) desired = Requested;
            else if (expected == Publishing) desired = PublishingRequested;
            else return false;
            if (state_.compare_exchange_weak(expected, desired)) return true;
        }
    }
    bool requested() const {
        const State state = state_.load();
        return state == Requested || state == PublishingRequested;
    }
    bool beginPublication() {
        State expected = Running;
        return state_.compare_exchange_strong(expected, Publishing);
    }
    void endPublication() {
        State expected = Publishing;
        if (!state_.compare_exchange_strong(expected, Running) && expected == PublishingRequested) {
            expected = PublishingRequested;
            state_.compare_exchange_strong(expected, Requested);
        }
    }
    void finish() { state_.store(Finished); }
    State state() const { return state_.load(); }
private:
    std::atomic<State> state_;
};
#endif
