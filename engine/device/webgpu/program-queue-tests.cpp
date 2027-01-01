// SPDX-License-Identifier: MIT
#include "program-queue.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>

// The order of the optional programs of a browser, without one. Each job here only leaves its letter.
namespace {
using engine::webgpu::ProgramQueue;

void require(bool fine, const char* what) {
    if (!fine)
        throw std::runtime_error(what);
}

struct Bench {
    ProgramQueue queue;
    std::string ran;

    void add(char name, bool high = false) {
        queue.add([this, name] { ran += name; }, high);
    }
    // `early` gives its place back before it throws, as a program does that waits for another one.
    void refuse(char name, bool early = false) {
        queue.add([this, name, early] {
            ran += name;
            if (early)
                queue.done();
            throw std::runtime_error({name});
        });
    }
    template<class Work>
    void throws(Work work, const char* name) {
        try {
            work();
        } catch (const std::runtime_error& error) {
            return require(std::string(error.what()) == name, "Another job threw");
        }
        throw std::logic_error("The job did not say why it failed");
    }
};

void order() {
    Bench bench;
    for (const char name : {'a', 'b', 'c', 'd'})
        bench.add(name);
    bench.add('e', true);
    require(bench.ran == "ab", "More than two compile at once");
    bench.queue.done();
    require(bench.ran == "abe", "An urgent program waits behind the others");
    bench.queue.pause();
    bench.queue.done(), bench.queue.done();
    require(bench.ran == "abe", "A paused queue went on");
    bench.queue.resume();
    require(bench.ran == "abecd", "A queue did not go on after its pause");
}

void failure() {
    for (const bool early : {false, true}) {
        Bench bench;
        bench.throws([&] { bench.refuse('a', early); }, "a");
        for (const char name : {'b', 'c', 'd'})
            bench.add(name);
        require(bench.ran == "abc", "A job that threw stopped the queue or kept its place");
        bench.queue.done();
        require(bench.ran == "abcd", "The queue forgot a job");
    }
    // Those behind it have nobody else to start them.
    Bench bench;
    bench.queue.pause();
    bench.refuse('a'), bench.refuse('b'), bench.add('c'), bench.add('d'), bench.add('e');
    bench.throws([&] { bench.queue.resume(); }, "a");
    require(bench.ran == "abcd", "A job that threw held back the next ones");
    bench.queue.done();
    require(bench.ran == "abcde", "The queue lost count");
}
} // namespace

int main() try {
    order();
    failure();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Program queue test failed. %s\n", error.what());
    return 1;
}
