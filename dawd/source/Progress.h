#pragma once

#include <functional>

// Progress and cancel of a long calculation without a parameter through every
// function: the job runner opens a Scope on its thread, the loops of the
// calculation call at (share). Without a Scope (the same function called
// directly) at() does nothing.
//
//     progress::Scope scope ([job] (double p) { job->progress = p; return ! job->cancel; });
//     auto f = progress::part (0.0, 0.4, [&] { return computeFeatures (a); });
//
// Inside part() the shares 0..1 of the inner loops become from..to of what is
// around it. When the function of the Scope returns false, at() throws
// Cancelled; the job runner catches it. Loops may report less than before
// (check(), several passes): the job runner keeps the highest value.
namespace dawd::progress
{
    struct Cancelled {};

    using Report = std::function<bool (double)>;   // 0..1; false = cancel

    struct State
    {
        Report report;
        double from = 0.0, to = 1.0;
    };

    inline thread_local State* current = nullptr;

    struct Scope
    {
        explicit Scope (Report r) : state { std::move (r) }, before (current) { current = &state; }
        ~Scope() { current = before; }
        Scope (const Scope&) = delete;
        Scope& operator= (const Scope&) = delete;

        State state;
        State* before;
    };

    inline void at (double share)
    {
        if (current != nullptr && ! current->report (current->from + (current->to - current->from) * share))
            throw Cancelled();
    }

    // Only the way to cancel, in work too short to count
    inline void check() { at (0.0); }

    template <typename Fn>
    auto part (double from, double to, Fn&& fn)
    {
        if (current == nullptr)
            return fn();

        struct Range
        {
            Range (double a, double b) : from (current->from), to (current->to)
            {
                current->from = from + (to - from) * a;
                current->to = from + (to - from) * b;
            }

            ~Range()
            {
                current->from = from;
                current->to = to;
            }

            double from, to;
        } range (from, to);

        at (0.0);
        return fn();
    }
}
