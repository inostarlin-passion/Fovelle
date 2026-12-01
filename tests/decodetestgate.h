#ifndef DECODETESTGATE_H
#define DECODETESTGATE_H

#include <atomic>

struct DecodeGate
{
    std::atomic<bool> entered{ false }, release{ false }, canceled{ false };
};
#endif
