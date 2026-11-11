// Placeholder test runner. Replaced by the real DSP tests.

#include "dsp/CremeEngine.h"

#include <iostream>

int main()
{
    creme::Engine engine;
    engine.prepare (48000.0, 512, 2);

    juce::AudioBuffer<float> buffer (2, 512);
    buffer.clear();
    engine.setParams ({});
    engine.process (buffer);

    std::cout << "ok" << std::endl;
    return 0;
}
