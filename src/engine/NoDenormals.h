#pragma once

#include <cstdint>

#if defined (__aarch64__) || defined (_M_ARM64)
 #define ELSEWHERE_NO_DENORMALS_ARM 1
#elif defined (__SSE__) || defined (_M_X64) || defined (_M_IX86_FP)
 #define ELSEWHERE_NO_DENORMALS_SSE 1
 #include <xmmintrin.h>
#endif

namespace elsewhere::engine
{

/**
    While it lives, the thread's floating point treats numbers too small to be normal as 0 (as
    they come in and as they're made), so a sound dying away to nothing gets there in silence
    instead of in a crawl of tiny numbers that are slow to work with and can't be heard. Put
    back as it was when it goes.

    Threads: the thread it's made on; real-time safe.
*/
class NoDenormals
{
public:
    NoDenormals() noexcept
    {
       #if ELSEWHERE_NO_DENORMALS_ARM
        asm volatile ("mrs %0, fpcr" : "=r" (was) : : "memory");
        const uint64_t flushed = was | (1ull << 24);       // FZ
        asm volatile ("msr fpcr, %0" : : "r" (flushed) : "memory");
       #elif ELSEWHERE_NO_DENORMALS_SSE
        was = _mm_getcsr();
        _mm_setcsr ((unsigned) was | 0x8040);               // flush to zero, denormals are zero
       #endif
    }

    ~NoDenormals()
    {
       #if ELSEWHERE_NO_DENORMALS_ARM
        asm volatile ("msr fpcr, %0" : : "r" (was) : "memory");
       #elif ELSEWHERE_NO_DENORMALS_SSE
        _mm_setcsr ((unsigned) was);
       #endif
    }

    NoDenormals (const NoDenormals&) = delete;
    NoDenormals& operator= (const NoDenormals&) = delete;

private:
    uint64_t was = 0;
};

} // namespace elsewhere::engine
