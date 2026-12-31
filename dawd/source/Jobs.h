#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>

// Background jobs for long ops (stem separation): run on their own
// thread, the message thread stays free. jobStatus reads progress and
// result; cancel aborts at the next step. A job only writes
// files — changes to the edit are made by the agent afterwards (e.g. addClip).
//
// Jobs in steps on the message thread (matchSound, tuneSound): they
// render, and the engine is not thread-safe. Each step (a render
// and a measurement) is its own message in the queue, commands run
// in between. Their state (work, with a throwaway edit) belongs to the job and
// dies with the JobList before the engine; the messages only hold a
// weak_ptr.
//
// Long analyses (detectTempo, analyze …) run on a thread of their own, so they
// do not wait for a separation of minutes. An analysis of the own song renders
// a copy of it in steps first and then goes on there (runAnalysis).
namespace dawd
{
    struct DawdContext;
    struct Job;

    struct JobWork
    {
        virtual ~JobWork() = default;
    };

    // Work in steps on the message thread (startSteppedJob): step() = one
    // piece, finish() writes the result. A finish() that sets
    // job.onMessageThread = false has handed the job over to a pool, which
    // then ends it.
    struct SteppedWork : JobWork
    {
        virtual bool step (DawdContext&, Job&) = 0;     // false = done
        virtual void finish (DawdContext&, Job&) = 0;
    };

    struct Job
    {
        juce::String id, kind;
        std::atomic<double> progress { 0.0 };
        std::atomic<int> step { 0 }, steps { 0 };   // renders done of at most steps (jobs in steps; 0 = not counted)
        std::atomic<bool> done { false }, cancel { false };
        std::mutex lock;
        juce::String error;      // under lock, valid when done
        juce::var result;        // under lock, valid when done
        juce::Time started = juce::Time::getCurrentTime();
        bool onMessageThread = false;    // in steps on the message thread (jobStatus does not wait there)
        std::shared_ptr<JobWork> work;   // message thread only
    };

    struct JobList
    {
        std::map<juce::String, std::shared_ptr<Job>> jobs;
        int next = 1;
        juce::ThreadPool pool { 1 };   // one job after the other — the models use all cores themselves
        juce::ThreadPool analyses { 1 };

        ~JobList()
        {
            for (auto& [id, j] : jobs)
                j->cancel = true;

            pool.removeAllJobs (true, 30000);
            analyses.removeAllJobs (true, 30000);
        }

        std::shared_ptr<Job> create (const juce::String& kind)
        {
            auto j = std::make_shared<Job>();
            j->id = "j" + juce::String (next++);
            j->kind = kind;
            jobs[j->id] = j;
            return j;
        }
    };
}
