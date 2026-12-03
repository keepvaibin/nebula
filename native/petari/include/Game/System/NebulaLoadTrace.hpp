#pragma once

// The times of the load measurements (--diagnostics scene-loads).
namespace NebulaLoadTrace {
    // Measurements of scene construction, without changing its ordering.
    // A phase of 1 ms or more is logged with what it spent on files and registration (NebulaLoadCost): the pages the
    // system read from the drive, the time in model, mesh and image registration, and the files loaded and their size.
    class Scope {
    public:
        explicit Scope(const char* name);
        ~Scope();
    private:
        const char* mName;
        unsigned long long mStart;
        unsigned long long mPageReads;
        unsigned long long mRegisterNs;
        unsigned long long mConvertNs;  // of mRegisterNs: images converted for the GPU (load_cost)
        unsigned long long mBytes;
        unsigned int mRegisters;
        unsigned int mFiles;
    };
    template<class F> void measure(const char* name, F&& work) { Scope span(name); work(); }
    void frame();
    void gameScene();
    // Creation order of the placed objects and the game's random state after them (the order proof).
    void sorted(const char* pName, int priority, int count);
    void placed(const char* pName, int zoneId);
    void placementDone();
}  // namespace NebulaLoadTrace
