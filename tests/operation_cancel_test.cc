#include "../src/operation_cancel.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

static void require(bool ok, const char *message) {
    if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

int main() {
    OperationCancel oldOperation, nextOperation;
    oldOperation.finish();
    require(!oldOperation.request(), "old operation rejects a delayed request");
    require(nextOperation.state() == OperationCancel::Running, "new operation has an independent token");
    require(nextOperation.request() && !nextOperation.request(), "only the first request succeeds");
    require(!nextOperation.beginPublication(), "requested operation cannot publish");
    nextOperation.finish();
    require(!nextOperation.request(), "finished cancellation rejects new requests");

    // Race cancellation and publication on distinct threads. If cancellation
    // wins first publication is blocked; if publication wins, the request is
    // deferred until its end. This does not test touch or physical refresh.
    for (int i = 0; i < 1000; ++i) {
        OperationCancel operation;
        std::atomic<int> ready(0);
        std::atomic<bool> go(false);
        bool cancelled = false, published = false;
        std::thread cancel([&] {
            ready.fetch_add(1);
            while (!go.load()) std::this_thread::yield();
            cancelled = operation.request();
        });
        std::thread publish([&] {
            ready.fetch_add(1);
            while (!go.load()) std::this_thread::yield();
            published = operation.beginPublication();
        });
        while (ready.load() != 2) std::this_thread::yield();
        go.store(true);
        cancel.join(); publish.join();
        require(cancelled, "a request is accepted unless the batch already finished");
        require(operation.state() == (published ? OperationCancel::PublishingRequested
                                                : OperationCancel::Requested),
                "request is either immediate or deferred, never lost");
        if (published) {
            operation.endPublication();
            require(!operation.beginPublication(), "deferred request blocks publication of the next item");
        }
        require(operation.requested(), "cancellation remains visible after publication ends");
        operation.finish();
        require(!operation.request() && !operation.beginPublication(), "finished operation rejects both transitions");
    }
    std::cout << "Operation cancellation token tests passed\n";
}
