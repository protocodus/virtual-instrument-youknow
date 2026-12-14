#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PublicParameterOrder.h"
#include "DSP/YouKnowActiveProductFidelity.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct YouKnowEditorFileTestAccess
{
    static void exportSelection (YouKnowAudioProcessorEditor& editor,
                                 const juce::File& selectedFile)
    {
        editor.exportPatchFile (selectedFile);
    }
};

namespace
{
using namespace youknow;

constexpr double sampleRate = 48000.0;
constexpr int blockSize = 512;
int failureCount = 0;

void expect (bool condition, const std::string& message)
{
    if (! condition)
    {
        ++failureCount;
        std::cerr << "FAIL: " << message << '\n';
    }
}

juce::Colour paletteColour (std::uint32_t rgb)
{
    return { static_cast<juce::uint8> ((rgb >> 16) & 0xffu),
             static_cast<juce::uint8> ((rgb >> 8) & 0xffu),
             static_cast<juce::uint8> (rgb & 0xffu) };
}

double relativeLuminance (juce::Colour colour)
{
    const auto linear = [] (double component)
    {
        return component <= 0.04045
            ? component / 12.92
            : std::pow ((component + 0.055) / 1.055, 2.4);
    };

    return 0.2126 * linear (colour.getFloatRed())
         + 0.7152 * linear (colour.getFloatGreen())
         + 0.0722 * linear (colour.getFloatBlue());
}

double contrastRatio (juce::Colour first, juce::Colour second)
{
    const auto firstLuminance = relativeLuminance (first);
    const auto secondLuminance = relativeLuminance (second);
    return (std::max (firstLuminance, secondLuminance) + 0.05)
         / (std::min (firstLuminance, secondLuminance) + 0.05);
}

juce::Colour compositeOver (juce::Colour foreground, juce::Colour background)
{
    const auto alpha = foreground.getFloatAlpha();
    const auto blend = [alpha] (float front, float back)
    {
        return front * alpha + back * (1.0f - alpha);
    };

    return juce::Colour::fromFloatRGBA (
        blend (foreground.getFloatRed(), background.getFloatRed()),
        blend (foreground.getFloatGreen(), background.getFloatGreen()),
        blend (foreground.getFloatBlue(), background.getFloatBlue()), 1.0f);
}

struct ParameterExpectation
{
    const char* id;
    float defaultValue;
    float tolerance;
};

// The extension defaults preserve the base compatibility model: no velocity
// response, nominal zero Unit Character, six voices, and the delay lines' still
// voiced noise at its modelled level.
constexpr auto expectedParameters = std::to_array<ParameterExpectation> ({
    { parameters::volume,      0.80f,  1.0e-5f },
    { parameters::benderDco,   0.30f,  1.0e-5f },
    { parameters::benderVcf,   0.0f,   1.0e-5f },
    { parameters::benderLfo,   0.0f,   1.0e-5f },
    { parameters::portamento,  0.0f,   1.0e-5f },
    { parameters::legacyKeyMode, 0.0f, 1.0e-5f },
    { parameters::legacyChorus,  0.0f, 1.0e-5f },
    { parameters::poly1,       1.0f,   1.0e-5f },
    { parameters::poly2,       0.0f,   1.0e-5f },
    { parameters::lfoRate,     0.42f,  1.0e-5f },
    { parameters::lfoDelay,    0.0f,   1.0e-5f },
    { parameters::dcoLfo,      0.0f,   1.0e-5f },
    { parameters::pwm,         0.30f,  1.0e-5f },
    { parameters::pwmMode,     1.0f,   1.0e-5f },
    { parameters::range,       1.0f,   1.0e-5f },
    { parameters::saw,         1.0f,   1.0e-5f },
    { parameters::pulse,       0.0f,   1.0e-5f },
    { parameters::sub,         0.0f,   1.0e-5f },
    { parameters::noise,       0.0f,   1.0e-5f },
    { parameters::highPass,    1.0f,   1.0e-5f },
    { parameters::cutoff,      0.62f,  1.0e-5f },
    { parameters::resonance,   0.10f,  1.0e-5f },
    { parameters::envPolarity, 0.0f,   1.0e-5f },
    { parameters::vcfEnv,      0.35f,  1.0e-5f },
    { parameters::vcfLfo,      0.0f,   1.0e-5f },
    { parameters::keyFollow,   0.50f,  1.0e-5f },
    { parameters::vcaMode,     0.0f,   1.0e-5f },
    { parameters::vcaLevel,    0.80f,  1.0e-5f },
    { parameters::attack,      0.0f,   1.0e-5f },
    { parameters::decay,       0.45f,  1.0e-5f },
    { parameters::sustain,     0.70f,  1.0e-5f },
    { parameters::release,     0.30f,  1.0e-5f },
    { parameters::chorusI,     0.0f,   1.0e-5f },
    { parameters::chorusII,    0.0f,   1.0e-5f },
    { parameters::transpose,   0.0f,   1.0e-5f },
    { parameters::masterTune,  0.0f,   1.0e-5f },
    { parameters::velocity,    0.0f,   1.0e-5f },
    { parameters::calibration, 1.0f,   1.0e-5f },
    { parameters::chorusNoise, Chorus::defaultNoiseScale, 1.0e-5f },
    { parameters::polyphony,   6.0f,   1.0e-5f },
    { parameters::legacyHq,    1.0f,   1.0e-5f },
    { parameters::quality,     0.0f,   1.0e-5f },
    { parameters::vcfTanhMode,
      static_cast<float> (YouKnowAudioProcessor::vcfTanhDefaultChoice),
      1.0e-5f },
    { parameters::vcfFastEarlyMode,
      static_cast<float> (
          YouKnowAudioProcessor::vcfFastEarlyDefaultChoice),
      1.0e-5f },
    { parameters::vcfSolverMode,
      static_cast<float> (YouKnowAudioProcessor::vcfSolverDefaultChoice),
      1.0e-5f },
    { parameters::aging,       0.5f,   1.0e-5f },
    { parameters::pitchBend,   0.0f,   1.0e-5f },
    { parameters::modulation,  0.0f,   1.0e-5f },
    { parameters::outputSelector, 0.0f, 1.0e-5f },
    { parameters::outputLoad,   0.0f,  1.0e-5f },
    { parameters::outputCapacitance, 0.0f, 1.0e-5f },
    { parameters::originalPerformance, 1.0f, 1.0e-5f },
    { parameters::outputRoute, 0.0f, 1.0e-5f },
    { parameters::headphoneLoad, 0.0f, 1.0e-5f },
    { parameters::outputTrimDb, 0.0f, 1.0e-5f },
    { parameters::aftertouchVcf, 0.0f, 1.0e-5f },
    { parameters::aftertouchVca, 0.0f, 1.0e-5f },
    { parameters::aftertouchLfo, 0.0f, 1.0e-5f },
    { parameters::velocityVcf, 0.0f, 1.0e-5f },
    { parameters::velocityPwm, 0.0f, 1.0e-5f },
    { parameters::unisonSync, 0.0f, 1.0e-5f },
    { parameters::unisonSpread, 0.0f, 1.0e-5f },
    { parameters::chorusMono, 0.0f, 1.0e-5f },
});

float parameterValue (const YouKnowAudioProcessor& processor, const char* id)
{
    const auto* value = processor.parameters.getRawParameterValue (id);
    expect (value != nullptr, std::string ("missing parameter ") + id);
    return value != nullptr ? value->load (std::memory_order_relaxed) : 0.0f;
}

void setParameterValue (YouKnowAudioProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.parameters.getParameter (id);
    expect (parameter != nullptr, std::string ("cannot set missing parameter ") + id);
    if (parameter != nullptr)
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

bool bufferIsFinite (const juce::AudioBuffer<float>& buffer)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        const auto* samples = buffer.getReadPointer (channel);
        for (int index = 0; index < buffer.getNumSamples(); ++index)
            if (! std::isfinite (samples[index]))
                return false;
    }
    return true;
}

float bufferPeak (const juce::AudioBuffer<float>& buffer)
{
    float peak = 0.0f;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        peak = std::max (peak, buffer.getMagnitude (channel, 0, buffer.getNumSamples()));
    return peak;
}

// The output summer's resistors and the volume wiper carry Johnson-Nyquist
// noise for as long as the unit is powered, so an instrument with nothing
// sounding is silent to its own noise floor rather than to digital zero.
// Checks that used to read `== 0.0f` therefore have to bound the output by
// that floor. It is measured here from a second processor prepared and set up
// exactly like the one under test, so the bound is this instrument idling
// rather than a level chosen in this file, and it tracks whatever the model
// does to the floor later. Measure over at least as many blocks as the check
// spans: the peak of a random process grows with the window.
// The output stage's resistor floors follow the jack board's temperature
// through Johnson's law, so a processor whose chassis is warm idles above
// a cold reference's floor by sqrt (T / 298.15 K) with T the chassis law the
// display reports (the same expression the engine scales the floor with).
// Read after the block under test, so the bound is the block's highest
// temperature; the tiny margin covers the engine's per-pass resampling.
float warmIdleFloorBound (const YouKnowAudioProcessor& processor, float coldFloor)
{
    const float kelvinRatio = (processor.getTemperatureForDisplay() + 273.15f) / 298.15f;
    return coldFloor * std::sqrt (kelvinRatio) * (1.0f + 1.0e-5f);
}

template <typename SetUp>
float idleNoiseFloor (SetUp&& setUp, int blocks)
{
    YouKnowAudioProcessor reference;
    reference.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    reference.prepareToPlay (sampleRate, blockSize);
    setUp (reference);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer empty;
    float peak = 0.0f;
    for (int block = 0; block < blocks; ++block)
    {
        buffer.clear();
        reference.processBlock (buffer, empty);
        peak = std::max (peak, bufferPeak (buffer));
    }
    reference.releaseResources();
    return peak;
}

juce::Image renderEditorSnapshot (juce::AudioProcessorEditor& editor)
{
    juce::Image snapshot (juce::Image::ARGB, editor.getWidth(), editor.getHeight(), true);
    juce::Graphics graphics (snapshot);
    editor.paintEntireComponent (graphics, true);
    return snapshot;
}

juce::Component* findDescendantNamed (juce::Component& parent,
                                      const juce::String& name)
{
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (child->getName() == name)
            return child;
        if (auto* match = findDescendantNamed (*child, name))
            return match;
    }
    return nullptr;
}

template <typename ComponentType>
void collectDescendantsOfType (juce::Component& parent,
                               std::vector<ComponentType*>& result)
{
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (auto* wanted = dynamic_cast<ComponentType*> (child))
            result.push_back (wanted);
        collectDescendantsOfType (*child, result);
    }
}

bool containsTooltipWindow (juce::Component& parent)
{
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (dynamic_cast<juce::TooltipWindow*> (child) != nullptr
            || containsTooltipWindow (*child))
            return true;
    }
    return false;
}

juce::MouseEvent mouseEventFor (juce::Component& component,
                                juce::Point<float> position,
                                juce::ModifierKeys modifiers)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(),
             position, modifiers, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &component, &component, now, position, now, 1, false };
}

juce::Label* findDescendantLabelWithText (juce::Component& parent,
                                          const juce::String& text)
{
    const auto wanted = text.removeCharacters (" \t\r\n");
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (auto* label = dynamic_cast<juce::Label*> (child);
            label != nullptr
                && label->getText().removeCharacters (" \t\r\n") == wanted)
            return label;
        if (auto* match = findDescendantLabelWithText (*child, text))
            return match;
    }
    return nullptr;
}

juce::Label* findSliderTextBox (juce::Slider& slider)
{
    for (int index = 0; index < slider.getNumChildComponents(); ++index)
        if (auto* label = dynamic_cast<juce::Label*> (
                slider.getChildComponent (index)))
            return label;
    return nullptr;
}

float realTextWidth (const juce::Font& font, const juce::String& text)
{
    return juce::GlyphArrangement::getStringWidth (font, text);
}

bool labelTextFitsAtItsDeclaredSize (const juce::Label& label)
{
    const auto available = label.getLocalBounds().toFloat();
    const auto& font = label.getFont();
    if (available.getWidth() <= 0.0f || available.getHeight() < font.getHeight())
        return false;

    if (realTextWidth (font, label.getText()) <= available.getWidth())
        return true;

    // The editor's label renderer deliberately permits two lines. Long utility
    // captions therefore still count as full-size text when each word fits a
    // line and the component has room for both lines; relying on JUCE's final
    // horizontal squeeze would make the nominal font-size check meaningless.
    juce::StringArray words;
    words.addTokens (label.getText(), " \t\r\n", "");
    if (words.size() < 2 || available.getHeight() < font.getHeight() * 1.8f)
        return false;

    for (const auto& word : words)
        if (realTextWidth (font, word) > available.getWidth())
            return false;
    return true;
}

bool isRotaryStyle (juce::Slider::SliderStyle style) noexcept
{
    return style == juce::Slider::Rotary
        || style == juce::Slider::RotaryHorizontalVerticalDrag
        || style == juce::Slider::RotaryVerticalDrag;
}

juce::Button* findDescendantButtonWithText (juce::Component& parent,
                                            const juce::String& text)
{
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (auto* button = dynamic_cast<juce::Button*> (child);
            button != nullptr && button->getButtonText() == text)
            return button;
        if (auto* match = findDescendantButtonWithText (*child, text))
            return match;
    }
    return nullptr;
}

int countDescendantButtonsWithText (juce::Component& parent,
                                    const juce::String& text)
{
    int count = 0;
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (auto* button = dynamic_cast<juce::Button*> (child);
            button != nullptr && button->getButtonText() == text)
            ++count;
        count += countDescendantButtonsWithText (*child, text);
    }
    return count;
}

bool hasDescendantButtonWithTextPrefix (juce::Component& parent,
                                        const juce::String& prefix)
{
    for (int index = 0; index < parent.getNumChildComponents(); ++index)
    {
        auto* child = parent.getChildComponent (index);
        if (auto* button = dynamic_cast<juce::Button*> (child);
            button != nullptr
                && button->getButtonText().startsWithIgnoreCase (prefix))
            return true;
        if (hasDescendantButtonWithTextPrefix (*child, prefix))
            return true;
    }
    return false;
}

// The panel carries more than one selector -- the patch bar's and the quality
// ladder's -- so this asks for the one it means by name rather than taking
// whichever the child order happens to reach first.
juce::ComboBox* findDescendantComboBox (juce::Component& parent,
                                        const juce::String& name = "Patch selector")
{
    return dynamic_cast<juce::ComboBox*> (findDescendantNamed (parent, name));
}

struct HostChangeRecorder final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}

    void audioProcessorChanged (
        juce::AudioProcessor*, const ChangeDetails& details) override
    {
        ++changeCount;
        lastDetails = details;
    }

    void clear()
    {
        changeCount = 0;
        lastDetails = {};
    }

    int changeCount { 0 };
    ChangeDetails lastDetails {};
};

struct FirstParameterStateSaver final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor* processor,
                                         int, float) override
    {
        if (! saved)
        {
            saved = true;
            processor->getStateInformation (state);
        }
    }

    void audioProcessorChanged (
        juce::AudioProcessor*, const ChangeDetails&) override {}

    juce::MemoryBlock state;
    bool saved { false };
};

struct AutomationRecorder final : juce::AudioProcessorParameter::Listener
{
    explicit AutomationRecorder (juce::RangedAudioParameter& value) : parameter (value)
    {
        parameter.addListener (this);
    }
    ~AutomationRecorder() override { parameter.removeListener (this); }

    void parameterValueChanged (int, float value) override
    {
        events.push_back ('v');
        values.push_back (parameter.convertFrom0to1 (value));
    }
    void parameterGestureChanged (int, bool starting) override
    {
        events.push_back (starting ? 'b' : 'e');
    }
    void clear() { events.clear(); values.clear(); }

    juce::RangedAudioParameter& parameter;
    std::vector<char> events;
    std::vector<float> values;
};

float maximumBufferDifference (const juce::AudioBuffer<float>& first,
                               const juce::AudioBuffer<float>& second)
{
    if (first.getNumChannels() != second.getNumChannels()
        || first.getNumSamples() != second.getNumSamples())
        return std::numeric_limits<float>::infinity();

    float difference = 0.0f;
    for (int channel = 0; channel < first.getNumChannels(); ++channel)
        for (int sample = 0; sample < first.getNumSamples(); ++sample)
            difference = std::max (
                difference,
                std::abs (first.getSample (channel, sample)
                          - second.getSample (channel, sample)));
    return difference;
}

// A panel that rendered as one flat colour would still be "valid"; what we
// actually want to know is that it drew something.
bool snapshotHasDetail (const juce::Image& snapshot)
{
    if (! snapshot.isValid())
        return false;

    std::set<juce::uint32> distinct;
    for (int y = 0; y < snapshot.getHeight(); y += 4)
        for (int x = 0; x < snapshot.getWidth(); x += 4)
        {
            const auto pixel = snapshot.getPixelAt (x, y);
            if (pixel.getAlpha() < 250)
                return false;
            distinct.insert (pixel.getARGB());
            if (distinct.size() > 64)
                return true;
        }
    return distinct.size() > 8;
}

void renderBlocks (YouKnowAudioProcessor& processor, juce::AudioBuffer<float>& buffer,
                   int blocks)
{
    juce::MidiBuffer midi;
    for (int block = 0; block < blocks; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, midi);
    }
}

// Read the public panel rather than sharing the product-profile helper under
// test. The reference below selects each approved circuit and temperature
// profile explicitly, so removing a selection from the processor cannot
// change its oracle too.
EngineParameters fidelityReferenceParameters (const YouKnowAudioProcessor& processor)
{
    const auto patch = processor.currentPatch();
    const auto value = [&processor] (const char* id)
    {
        return parameterValue (processor, id);
    };
    EngineParameters result;
    result.lfoRate = patch.lfoRate;
    result.lfoDelay = patch.lfoDelay;
    result.dcoLfoDepth = patch.dcoLfo;
    result.pwmDepth = patch.pwm;
    result.noiseLevel = patch.noise;
    result.cutoff = patch.cutoff;
    result.resonance = patch.resonance;
    result.envDepth = patch.vcfEnv;
    result.vcfLfoDepth = patch.vcfLfo;
    result.keyFollow = patch.keyFollow;
    result.vcaLevel = patch.vcaLevel;
    result.attack = patch.attack;
    result.decay = patch.decay;
    result.sustain = patch.sustain;
    result.release = patch.release;
    result.subLevel = patch.sub;
    result.range = patch.range;
    result.sawEnabled = patch.saw;
    result.pulseEnabled = patch.pulse;
    result.pwmSource = patch.pwmSource;
    result.vcaMode = patch.vcaMode;
    result.envPolarity = patch.envPolarity;
    result.highPass = patch.highPass;
    result.chorus = patch.chorus;
    result.volume = value (parameters::volume);
    result.outputTrimDb = value (parameters::outputTrimDb);
    result.benderDcoDepth = value (parameters::benderDco);
    result.benderVcfDepth = value (parameters::benderVcf);
    result.benderLfoDepth = value (parameters::benderLfo);
    result.portamento = value (parameters::portamento);
    result.keyMode = keyModeFor (value (parameters::poly1) > 0.5f,
                                 value (parameters::poly2) > 0.5f);
    result.keyTranspose = juce::roundToInt (value (parameters::transpose));
    result.masterTuneCents = value (parameters::masterTune);
    result.velocityDepth = value (parameters::velocity);
    result.aftertouchVcfDepth = value (parameters::aftertouchVcf);
    result.aftertouchVcaDepth = value (parameters::aftertouchVca);
    result.aftertouchLfoDepth = value (parameters::aftertouchLfo);
    result.velocityVcfDepth = value (parameters::velocityVcf);
    result.velocityPwmDepth = value (parameters::velocityPwm);
    result.unisonSync = juce::roundToInt (value (parameters::unisonSync)) != 0;
    result.unisonSpread = value (parameters::unisonSpread);
    result.chorusMono = juce::roundToInt (value (parameters::chorusMono)) != 0;
    result.calibration = value (parameters::calibration);
    result.aging = value (parameters::aging);
    result.chorusNoise = value (parameters::chorusNoise);
    result.polyphony = juce::roundToInt (value (parameters::polyphony));
    result.vcfTanhMode = static_cast<VcfTanhMode> (
        juce::roundToInt (value (parameters::vcfTanhMode)));
    result.vcfFastEarlyMode = static_cast<VcfFastEarlyMode> (
        juce::roundToInt (value (parameters::vcfFastEarlyMode)));
    result.vcfSolverMode = static_cast<VcfSolverMode> (
        juce::roundToInt (value (parameters::vcfSolverMode)));
    result.outputSelector = static_cast<OutputNetwork::Selector> (
        juce::roundToInt (value (parameters::outputSelector)));
    constexpr std::array<float, 5> outputLoads { 0, 10000, 47000, 100000, 1000000 };
    result.outputLoadOhms = outputLoads[static_cast<std::size_t> (
        juce::roundToInt (value (parameters::outputLoad)))];
    constexpr std::array<float, 5> capacitances { 0, 480, 960, 2000, 5000 };
    result.outputCapacitancePf = capacitances[static_cast<std::size_t> (
        juce::roundToInt (value (parameters::outputCapacitance)))];
    result.outputRoute = static_cast<HeadphoneOutput::Route> (juce::roundToInt(value(parameters::outputRoute)));
    result.headphoneLoadOhms = YouKnowAudioProcessor::headphoneLoadOhmsForChoice(juce::roundToInt(value(parameters::headphoneLoad)));
    result.outputMono = processor.getTotalNumOutputChannels() == 1;
    // The product's own circuit selections, so a new one reaches the
    // reference the moment the processor takes it up.
    youknow::ActiveProductFidelityProfile::applyTo (result);
    return result;
}

void testProductFidelitySurvivesHostLifecycle()
{
    YouKnowAudioProcessor processor;
    // Isolate circuit-profile persistence against the measured-chart Direct
    // engine below; Original's two-ROM event chronology has separate coverage.
    setParameterValue (processor, parameters::originalPerformance, 0.0f);
    // Selected product, alternate VCF, and legacy HPF. The isolated
    // alternatives prove that this musical probe detects each selection.
    std::array<std::unique_ptr<YouKnowEngine>, 3> references;
    for (std::size_t index = 0; index < references.size(); ++index)
    {
        references[index] = std::make_unique<YouKnowEngine>();
        if (index != 2)
            expect (references[index]->configureHighPassSwitch (110.0),
                    "cannot configure the explicit HPF B reference");
        expect (references[index]->configureDcoTemperatureProxy (true, 25.0),
                "cannot configure the explicit product temperature reference");
        expect (references[index]->configureCoupledMixer (
                    CoupledSubMixer::evidenceCalibration()),
                "cannot configure the explicit candidate WAVE reference");
        expect (references[index]->configureChorusBbdTransferProfile (
                    ChorusBbdTransferProfile::ServicedBiasAsymmetric),
                "cannot configure the explicit candidate BBD reference");
        expect (references[index]->configureChorusBbdInsertionGainProfile (
                    ChorusBbdInsertionGainProfile::HoltersParkerJuno60Estimate),
                "cannot configure the explicit candidate BBD insertion reference");
        // C59 follows each card's fixed service input trim in the product.
        // Select it explicitly here so this independent lifecycle reference
        // catches a missing profile selection or a reset to the raw 82k path.
        expect (references[index]->configureServiceDerivedVcaCoupling (true),
                "cannot configure the explicit product C59 reference");
        expect (references[index]->configureChorusSupport (
                    youknow::ChorusSupportProfile::Nominal2SA1015Nonlinear),
                "cannot configure the explicit product chorus support reference");
        references[index]->selectConverterTimingProfile (
            YouKnowEngine::ConverterTimingProfile::MeasuredChartGeometry);
    }
    const auto referenceParameters = [&] (std::size_t index)
    {
        auto result = fidelityReferenceParameters (processor);
        if (index == 1)
        {
            result.useOriginalCardVcfCalibration = false;
            result.useServiced439522VcfCalibration = true;
        }
        return result;
    };
    processor.prepareToPlay (sampleRate, blockSize);
    for (std::size_t index = 0; index < references.size(); ++index)
    {
        auto& reference = *references[index];
        reference.prepare (sampleRate, blockSize, 1);
        reference.setParameters (referenceParameters (index));
    }

    const auto compare = [&] (const std::string& context, bool notes,
                             bool checkAlternatives = false)
    {
        const int referenceCount = checkAlternatives ? 3 : 1;
        const int factor = YouKnowAudioProcessor::oversamplingFactorForChoice (
            processor.getQualityChoice());
        std::array<float, 3> differences {};
        float peak = 0;
        bool finite = true;
        for (int block = 0; block < 8; ++block)
        {
            juce::MidiBuffer midi;
            for (int index = 0; index < referenceCount; ++index)
            {
                auto& reference = *references[static_cast<std::size_t> (index)];
                reference.setOversamplingFactor (factor);
                reference.setParameters (referenceParameters (static_cast<std::size_t> (index)));
            }
            if (notes && block == 0)
                for (int note : { 48, 55, 60, 64, 67, 72 })
                {
                    midi.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), 0);
                    for (int index = 0; index < referenceCount; ++index)
                        references[static_cast<std::size_t> (index)]->noteOn (note, 1.0f);
                }
            juce::AudioBuffer<float> actual (2, blockSize);
            actual.clear();
            processor.processBlock (actual, midi);
            finite = finite && bufferIsFinite (actual);
            peak = std::max (peak, actual.getMagnitude (0, blockSize));
            for (int index = 0; index < referenceCount; ++index)
            {
                juce::AudioBuffer<float> expected (2, blockSize);
                references[static_cast<std::size_t> (index)]->process (
                    expected.getWritePointer (0), expected.getWritePointer (1), blockSize);
                finite = finite && bufferIsFinite (expected);
                differences[static_cast<std::size_t> (index)] = std::max (
                    differences[static_cast<std::size_t> (index)],
                    maximumBufferDifference (actual, expected));
            }
        }
        expect (finite, context + " produced non-finite product/reference audio");
        expect (differences[0] <= 1.0e-7f,
                context + " lost the approved VCF/HPF/temperature profile: peak difference "
                    + std::to_string (differences[0]));
        if (checkAlternatives)
        {
            expect (peak > 1.0e-4f, "the product-fidelity probe was silent");
            expect (differences[1] > 1.0e-5f,
                    "the product-fidelity probe cannot detect alternate VCF calibration");
            expect (differences[2] > 1.0e-5f,
                    "the product-fidelity probe cannot detect the legacy HPF");
        }
    };

    compare ("Fresh instance", true, true);
    processor.setCurrentProgram (1);
    compare ("Factory recall during audio", false);
    juce::MemoryBlock savedFactory;
    processor.getStateInformation (savedFactory);
    processor.setCurrentProgram (0);
    compare ("INIT during audio", false);
    // Exercise all coupled switch legs, including their departing charge,
    // while the six physical VCF slots continue sounding.
    for (int mode : { 0, 2, 3, 1 })
    {
        setParameterValue (processor, parameters::highPass, static_cast<float> (mode));
        compare ("HPF switch " + std::to_string (mode), false);
    }
    processor.setStateInformation (savedFactory.getData(),
                                  static_cast<int> (savedFactory.getSize()));
    compare ("Session restore during audio", false);

    for (int quality : { 2, 1, 0 })
    {
        processor.reset();
        references[0]->resetForHostStop();
        setParameterValue (processor, parameters::quality, static_cast<float> (quality));
        // A live rate change waits for its five-millisecond safety fade.
        // Starting the chord in the same callback cancels that idle window
        // and correctly defers the change until the notes have finished.
        compare ("Idle quality transition " + std::to_string (quality), false);
        expect (processor.getOversamplingFactorForDisplay()
                    == YouKnowAudioProcessor::oversamplingFactorForChoice (quality),
                "the fidelity lifecycle test did not apply its quality change");
        compare ("Host reset and quality " + std::to_string (quality), true);
    }
    processor.releaseResources();
    processor.prepareToPlay (44100.0, blockSize);
    references[0]->prepare (44100.0, blockSize, 1);
    references[0]->setParameters (fidelityReferenceParameters (processor));
    compare ("Release and reprepare at a new host rate", true);
    processor.releaseResources();
}

// --------------------------------------------------------------------------

void testOutputConnectionsSurviveStateAndToneChanges()
{
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (3);
    setParameterValue (processor, parameters::outputSelector, 1);
    setParameterValue (processor, parameters::outputLoad, 2);
    setParameterValue (processor, parameters::outputCapacitance, 2);
    setParameterValue (processor, parameters::outputRoute, 1);
    setParameterValue (processor, parameters::headphoneLoad, 3);
    expect (!processor.currentProgramIsEdited(),
            "output connections marked the tone edited");
    const auto retained = [&processor] (const char* context)
    {
        expect (parameterValue (processor, parameters::outputSelector) == 1
                    && parameterValue (processor, parameters::outputLoad) == 2
                    && parameterValue (processor, parameters::outputCapacitance) == 2
                    && parameterValue (processor, parameters::outputRoute) == 1
                    && parameterValue (processor, parameters::headphoneLoad) == 3,
                std::string (context) + " changed output connections");
    };
    for (int program = 0; program < processor.getNumPrograms(); ++program)
    {
        processor.setCurrentProgram (program);
        retained ("program recall");
        expect (!processor.currentProgramIsEdited(),
                "connection settings left a recalled program edited");
    }
    processor.randomizeParameters (1);
    retained ("randomisation");
    processor.applyPatch (sysex::Patch {});
    retained ("tone recall");
    juce::MemoryBlock state;
    processor.getStateInformation (state);
    YouKnowAudioProcessor restored;
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    expect (parameterValue (restored, parameters::outputSelector) == 1
                && parameterValue (restored, parameters::outputLoad) == 2
                && parameterValue (restored, parameters::outputCapacitance) == 2
                && parameterValue (restored, parameters::outputRoute) == 1
                && parameterValue (restored, parameters::headphoneLoad) == 3,
            "output connections did not survive a session round trip");

    auto old = processor.parameters.copyState();
    for (int i = old.getNumChildren(); --i >= 0;)
    {
        const auto id = old.getChild (i).getProperty ("id").toString();
        if (id == parameters::outputSelector || id == parameters::outputLoad
            || id == parameters::outputCapacitance || id == parameters::outputRoute
            || id == parameters::headphoneLoad)
            old.removeChild (i, nullptr);
    }
    const auto xml = old.createXml();
    expect (xml != nullptr, "cannot serialize a pre-connection session");
    if (xml != nullptr)
    {
        juce::MemoryBlock legacy;
        juce::AudioProcessor::copyXmlToBinary (*xml, legacy);
        restored.setStateInformation (legacy.getData(), static_cast<int> (legacy.getSize()));
        expect (parameterValue (restored, parameters::outputSelector) == 0
                    && parameterValue (restored, parameters::outputLoad) == 0
                    && parameterValue (restored, parameters::outputCapacitance) == 0
                    && parameterValue (restored, parameters::outputRoute) == 0
                    && parameterValue (restored, parameters::headphoneLoad) == 0,
                "an older session inherited live output connections instead of High/Open");
    }
    const auto* selector = dynamic_cast<const juce::AudioParameterChoice*> (
        processor.parameters.getParameter (parameters::outputSelector));
    const auto* load = dynamic_cast<const juce::AudioParameterChoice*> (
        processor.parameters.getParameter (parameters::outputLoad));
    expect (selector != nullptr && selector->choices == juce::StringArray { "High", "Medium", "Low" },
            "output selector choice ordinals changed");
    expect (load != nullptr && load->choices == juce::StringArray {
                "Open", "10 kOhm", "47 kOhm", "100 kOhm", "1 MOhm" },
            "output load choice ordinals changed");
    const auto* capacitance = dynamic_cast<const juce::AudioParameterChoice*> (
        processor.parameters.getParameter (parameters::outputCapacitance));
    expect (capacitance != nullptr && capacitance->choices == juce::StringArray {
                "0 pF (no cable)", "480 pF (GS-6 3 m)", "960 pF (GS-6 6 m)",
                "2000 pF (external load)", "5000 pF (external load)" },
            "output capacitance choices no longer state the added physical load");
    for (int choice = 0; choice < YouKnowAudioProcessor::outputCapacitanceChoiceCount; ++choice)
        if (capacitance != nullptr)
            expect (static_cast<const juce::RangedAudioParameter*>(capacitance)
                        ->getValueForText (capacitance->choices[choice])
                        == capacitance->convertTo0to1 (float(choice)),
                    "output capacitance text does not restore its choice");

    // A session from immediately before capacitance existed must retain its
    // chosen resistance/selector while restoring 0 pF, rather than inherit a
    // cable selected on the live instance. Malformed known values reject the
    // complete state before APVTS can convert a nonfinite choice to an index.
    auto preCable = processor.parameters.copyState();
    for (int i = preCable.getNumChildren(); --i >= 0;)
        if (preCable.getChild(i).getProperty("id").toString() == parameters::outputCapacitance)
            preCable.removeChild(i, nullptr);
    const auto restoreTree = [&](const juce::ValueTree& tree)
    {
        juce::MemoryBlock data;
        if (const auto serialised = tree.createXml())
            juce::AudioProcessor::copyXmlToBinary(*serialised, data);
        restored.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    };
    setParameterValue(restored, parameters::outputCapacitance, 4);
    restoreTree(preCable);
    expect (parameterValue(restored, parameters::outputSelector) == 1
                && parameterValue(restored, parameters::outputLoad) == 2
                && parameterValue(restored, parameters::outputCapacitance) == 0,
            "pre-cable session did not preserve resistance and default to 0 pF");
    setParameterValue(restored, parameters::outputCapacitance, 2);
    for (const auto* malformed : { "nan", "inf", "1e100" })
    {
        auto poisoned = processor.parameters.copyState();
        for (auto child : poisoned)
            if (child.getProperty("id").toString() == parameters::outputCapacitance)
                child.setProperty("value", malformed, nullptr);
        restoreTree(poisoned);
        expect (parameterValue(restored, parameters::outputCapacitance) == 2
                    && parameterValue(restored, parameters::outputLoad) == 2,
                "malformed capacitance state partially replaced a working connection");
    }
    for (const auto* id : { parameters::outputRoute, parameters::headphoneLoad })
    {
        const auto* choice = dynamic_cast<const juce::AudioParameterChoice*> (
            processor.parameters.getParameter(id));
        expect(choice != nullptr && choice->getVersionHint() == 12 && !choice->isAutomatable(),
               "PHONES parameter did not append with the session policy");
        if (choice != nullptr)
            for (int i=0;i<choice->choices.size();++i)
                expect(static_cast<const juce::RangedAudioParameter*>(choice)->getValueForText(choice->choices[i]) == choice->convertTo0to1(float(i)),
                       "PHONES route/load text failed to roundtrip");
        for (const auto* malformed : { "nan", "inf", "1e100" })
        {
            auto bad=processor.parameters.copyState();
            for (auto child : bad)
                if(child.getProperty("id").toString()==id) child.setProperty("value",malformed,nullptr);
            setParameterValue(restored, parameters::outputRoute, 1);
            setParameterValue(restored, parameters::headphoneLoad, 2);
            restoreTree(bad);
            expect(parameterValue(restored,parameters::outputRoute)==1
                   && parameterValue(restored,parameters::headphoneLoad)==2,
                   "malformed PHONES state partially replaced a working connection");
        }
    }
    auto prePhones=processor.parameters.copyState();
    for(int i=prePhones.getNumChildren();--i>=0;)
    {
        const auto id=prePhones.getChild(i).getProperty("id").toString();
        if(id==parameters::outputRoute || id==parameters::headphoneLoad) prePhones.removeChild(i,nullptr);
    }
    restoreTree(prePhones);
    expect(parameterValue(restored,parameters::outputRoute)==0
           && parameterValue(restored,parameters::headphoneLoad)==0
           && parameterValue(restored,parameters::outputLoad)==2,
           "pre-PHONES session did not retain LINE connection and default load");
}

void testOutputConnectionsReachMonoAndStereoAudio()
{
    for (bool mono : { false, true })
    {
        YouKnowAudioProcessor processor;
        // This oracle compares the connection adapter with a Direct engine.
        setParameterValue (processor, parameters::originalPerformance, 0.0f);
        auto layout = processor.getBusesLayout();
        layout.outputBuses.set (0, mono ? juce::AudioChannelSet::mono()
                                      : juce::AudioChannelSet::stereo());
        expect (processor.setBusesLayout (layout), "cannot configure output bus for connection test");
        processor.setCurrentProgram (1);
        setParameterValue (processor, parameters::quality, 0);
        processor.prepareToPlay (sampleRate, blockSize);
        YouKnowEngine reference;
        ActiveProductFidelityProfile::configureBeforePrepare (reference);
        reference.selectConverterTimingProfile (
            YouKnowEngine::ConverterTimingProfile::MeasuredChartGeometry);
        reference.prepare (sampleRate, blockSize, 1);
        float peak = 0, worst = 0;
        // All published load choices and selectors are reached while audio
        // runs. The direct engine must also receive mono loading *before*
        // the processor folds its returned pair into the one host channel.
        for (int choice = 0; choice < 9; ++choice)
        {
            setParameterValue (processor, parameters::outputSelector, static_cast<float> (choice % 3));
            setParameterValue (processor, parameters::outputLoad, static_cast<float> (choice % 5));
            setParameterValue (processor, parameters::outputRoute, choice >= 5 ? 1.0f : 0.0f);
            setParameterValue (processor, parameters::headphoneLoad, float(std::max(0,choice-5)));
            setParameterValue (processor, parameters::outputCapacitance, static_cast<float> (choice % 5));
            reference.setParameters (fidelityReferenceParameters (processor));
            for (int block = 0; block < 4; ++block)
            {
                juce::MidiBuffer midi;
                if (choice == 0 && block == 0)
                    for (int note : { 48, 60, 67 })
                    {
                        midi.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), 0);
                        reference.noteOn (note, 1.0f);
                    }
                juce::AudioBuffer<float> actual (mono ? 1 : 2, blockSize);
                actual.clear();
                processor.processBlock (actual, midi);
                std::array<float, blockSize> left {}, right {};
                reference.process (left.data(), right.data(), blockSize);
                expect (bufferIsFinite (actual), "output connection produced nonfinite host audio");
                peak = std::max (peak, actual.getMagnitude (0, blockSize));
                for (int i = 0; i < blockSize; ++i)
                {
                    const float expected = mono ? .5f * (left[i] + right[i]) : left[i];
                    worst = std::max (worst, std::abs (actual.getSample (0, i) - expected));
                    if (!mono)
                        worst = std::max (worst, std::abs (actual.getSample (1, i) - right[i]));
                }
            }
        }
        expect (peak > 1e-4f, "output connection parity fixture was silent");
        expect (worst < 2e-6f, std::string (mono ? "mono" : "stereo")
                    + " output connections differ from the direct engine by " + std::to_string (worst));
        processor.releaseResources();
    }
}

// The macOS-only VST3 bundle test locates the standard Bypass and Program
// parameters immediately after the public ones, so a parameter added to the
// layout without being added to the shared order list pushes them out of
// position and fails there -- and only there. That is how main went red when
// `VCF Tanh` and `VCF Fast Early` were added, and stayed red. Check the same
// list against the live processor here, where every platform runs it.
void testPublicParameterOrderMatchesTheSharedList()
{
    YouKnowAudioProcessor processor;
    const auto& live = processor.getParameters();
    const auto& shared = youknow::tests::publicParameterOrder;

    expect (live.size() == static_cast<int> (shared.size()),
            "the processor exposes " + std::to_string (live.size())
                + " public parameters but Tests/PublicParameterOrder.h lists "
                + std::to_string (shared.size())
                + "; append the new one there or the macOS VST3 bundle test "
                  "will fail on Bypass/Program placement");
    if (live.size() != static_cast<int> (shared.size()))
        return;

    for (std::size_t index = 0; index < shared.size(); ++index)
    {
        const auto* parameter = live[static_cast<int> (index)];
        expect (parameter != nullptr
                    && parameter->getName (128)
                           == juce::String (shared[index].name),
                "public parameter " + std::to_string (index)
                    + " is not " + shared[index].name
                    + "; Tests/PublicParameterOrder.h is out of order");
        const auto* hosted =
            dynamic_cast<const juce::HostedAudioProcessorParameter*> (parameter);
        expect (hosted != nullptr
                    && hosted->getParameterID()
                           == juce::String (shared[index].id),
                "public parameter " + std::to_string (index)
                    + " does not carry the id " + shared[index].id);
        expect (parameter != nullptr
                    && parameter->isAutomatable() == shared[index].automatable,
                std::string ("unexpected automation policy for ") + shared[index].id);
    }
}

void testParameterContract()
{
    YouKnowAudioProcessor processor;

    expect (processor.getParameters().size() == static_cast<int> (expectedParameters.size()),
            "parameter count changed without the contract being updated");

    std::set<juce::String> seen;
    for (const auto& expected : expectedParameters)
    {
        const auto* parameter = processor.parameters.getParameter (expected.id);
        expect (parameter != nullptr, std::string ("missing parameter ") + expected.id);
        if (parameter == nullptr)
            continue;

        expect (seen.insert (expected.id).second,
                std::string ("duplicate parameter ") + expected.id);
        expect (std::abs (parameterValue (processor, expected.id) - expected.defaultValue)
                    <= expected.tolerance,
                std::string ("unexpected default for ") + expected.id);
        expect (parameter->getName (64).isNotEmpty(),
                std::string ("parameter has no name: ") + expected.id);
    }

    // Every control the panel names has to exist, or the editor would attach to
    // nothing and the layout check would be testing a fiction.
    for (const auto& control : panel::controls())
        expect (processor.parameters.getParameter (control.parameterId) != nullptr,
                std::string ("panel names a parameter the processor does not have: ")
                    + control.parameterId);

    if (const auto* character = processor.parameters.getParameter (parameters::calibration))
    {
        expect (character->getName (64) == "Unit Character",
                "the compatibility id is not presented as Unit Character");
        constexpr int historicalCalibrationHostIndex = 33;
        expect (processor.getParameters().size() > historicalCalibrationHostIndex
                    && processor.getParameters()[historicalCalibrationHostIndex]
                           == character,
                "the calibration compatibility parameter moved from host index 33");
    }

    // JUCE sorts AUv2 parameters first by the version hint and then by the
    // unsigned hash of the id. This is the exact order shipped before the
    // quality ladder; retaining it prevents Logic/GarageBand automation lanes
    // from silently attaching to different controls.
    constexpr auto historicalAuOrder = std::to_array<const char*> ({
        parameters::legacyHq, parameters::pwm, parameters::saw,
        parameters::sub, parameters::vcaLevel, parameters::lfoRate,
        parameters::decay, parameters::noise, parameters::pulse,
        parameters::range, parameters::polyphony, parameters::portamento,
        parameters::vcaMode, parameters::benderDco, parameters::benderLfo,
        parameters::benderVcf, parameters::envPolarity, parameters::transpose,
        parameters::release, parameters::chorusNoise, parameters::calibration,
        parameters::keyFollow, parameters::velocity, parameters::masterTune,
        parameters::resonance, parameters::sustain, parameters::highPass,
        parameters::lfoDelay, parameters::attack, parameters::legacyChorus,
        parameters::cutoff, parameters::dcoLfo, parameters::vcfEnv,
        parameters::vcfLfo, parameters::legacyKeyMode, parameters::volume,
        parameters::pwmMode, parameters::poly1, parameters::poly2,
        parameters::chorusI, parameters::chorusII
    });
    std::vector<const juce::RangedAudioParameter*> auParameters;
    for (const auto& expected : expectedParameters)
        if (const auto* parameter = processor.parameters.getParameter (expected.id))
            auParameters.push_back (parameter);
    std::sort (auParameters.begin(), auParameters.end(), [] (const auto* a, const auto* b)
    {
        if (a->getVersionHint() != b->getVersionHint())
            return a->getVersionHint() < b->getVersionHint();
        return static_cast<juce::uint32> (a->paramID.hashCode())
             < static_cast<juce::uint32> (b->paramID.hashCode());
    });
    expect (auParameters.size() == historicalAuOrder.size() + 22,
            "the Audio Unit parameter contract has an unexpected size");
    if (const auto* trim = processor.parameters.getParameter (parameters::outputTrimDb))
    {
        expect (trim->getVersionHint() == 13 && trim->isAutomatable()
                    && auParameters.size() >= 9
                    && auParameters[auParameters.size() - 9] == trim
                    && trim->getNormalisableRange().start == -48.0f
                    && trim->getNormalisableRange().end == 48.0f,
                "output trim did not append its documented range and AU position");
    }
    for (const auto* extId : { parameters::aftertouchVcf, parameters::aftertouchVca,
                               parameters::aftertouchLfo, parameters::velocityVcf,
                               parameters::velocityPwm, parameters::unisonSync,
                               parameters::unisonSpread, parameters::chorusMono })
    {
        if (const auto* ext = processor.parameters.getParameter (extId))
            expect (ext->getVersionHint() == 15 && ext->isAutomatable(),
                    std::string ("unexpected AU contract for ") + extId);
    }
    if (const auto* capacitance = processor.parameters.getParameter (parameters::outputCapacitance))
    {
        expect (capacitance->getVersionHint() == 10 && !capacitance->isAutomatable()
                    && auParameters.size() > 50 && auParameters[50] == capacitance,
                "output capacitance did not append after every historical AU parameter");
        // Earlier AU positions are anchored below; later appends cannot move
        // this parameter or shorten the prefix that is checked independently.
    }
    for (std::size_t index = 0;
         index < historicalAuOrder.size() && index < auParameters.size(); ++index)
        expect (auParameters[index]->paramID == historicalAuOrder[index],
                "historical Audio Unit parameter moved at index "
                    + std::to_string (index));
    if (const auto* legacy = processor.parameters.getParameter (parameters::legacyHq))
        expect (legacy->getVersionHint() == 1,
                "the historical HQ Audio Unit version hint changed");
    if (const auto* quality = processor.parameters.getParameter (parameters::quality))
    {
        expect (quality->getVersionHint() == 3,
                "Quality was not appended after both historical AU layouts");
        expect (auParameters.size() >= 9
                    && auParameters[41] == quality,
                "Quality moved from its appended Audio Unit position");
    }
    if (const auto* vcfTanh = processor.parameters.getParameter (
            parameters::vcfTanhMode))
    {
        expect (vcfTanh->getVersionHint() == 4,
                "VCF Tanh was not appended after the quality ladder");
        expect (auParameters.size() >= 8
                    && auParameters[42] == vcfTanh,
                "VCF Tanh moved from its appended Audio Unit position");
        expect (! vcfTanh->isAutomatable(),
                "VCF Tanh is offered to the host as automatable");
        const auto* choice = dynamic_cast<const juce::AudioParameterChoice*> (
            vcfTanh);
        expect (choice != nullptr && choice->choices.size() == 3
                    && choice->choices[0] == "Exact"
                    && choice->choices[1] == "Fast"
                    && choice->choices[2] == "Poly",
                "the VCF Tanh ordinal contract changed: Exact and Fast are "
                "published session ordinals and Poly is appended after them");
        // The one default beside VCF Solver that is not the conservative end
        // of its ladder: new instances start on the appended polynomial
        // kernel, the 2026-08-24 CPU pass. Pin it against silent drift in
        // either direction.
        expect (YouKnowAudioProcessor::vcfTanhDefaultChoice == 2
                    && choice->getIndex()
                           == YouKnowAudioProcessor::vcfTanhDefaultChoice,
                "a new instance no longer starts on the Poly tanh kernel");
    }
    if (const auto* vcfFastEarly = processor.parameters.getParameter (
            parameters::vcfFastEarlyMode))
    {
        expect (vcfFastEarly->getVersionHint() == 5,
                "VCF Fast Early was not appended after VCF Tanh");
        expect (auParameters.size() >= 7
                    && auParameters[43] == vcfFastEarly,
                "VCF Fast Early moved from its appended Audio Unit position");
        expect (! vcfFastEarly->isAutomatable(),
                "VCF Fast Early is offered to the host as automatable");
        const auto* choice = dynamic_cast<const juce::AudioParameterChoice*> (
            vcfFastEarly);
        expect (choice != nullptr && choice->choices.size() == 2
                    && choice->choices[0] == "Hermite"
                    && choice->choices[1] == "Cubic",
                "the VCF Fast Early two-choice ordinal contract changed");
    }
    if (const auto* vcfSolver = processor.parameters.getParameter (
            parameters::vcfSolverMode))
    {
        expect (vcfSolver->getVersionHint() == 6,
                "VCF Solver was not appended after VCF Fast Early");
        // The one control on the deck whose default is not the conservative
        // end of its own ladder. It was put there deliberately, by ear, so
        // pin it: drifting back to Merson would silently double the filter's
        // CPU, and drifting further is not possible without a new rung.
        expect (YouKnowAudioProcessor::vcfSolverDefaultChoice
                    == YouKnowAudioProcessor::vcfSolverChoiceCount - 1,
                "the shipped VCF Solver default is no longer the cheapest rung");
        expect (std::strcmp (YouKnowAudioProcessor::vcfSolverChoiceName (
                                 YouKnowAudioProcessor::
                                     vcfSolverDefaultChoice),
                             "Normal") == 0,
                "the shipped VCF Solver default is not the Normal rung");
        // The player's names carry no method, and the tooltip carries the
        // method. Neither half may quietly become the other.
        for (int rung = 0;
             rung < YouKnowAudioProcessor::vcfSolverChoiceCount; ++rung)
        {
            const juce::String name (
                YouKnowAudioProcessor::vcfSolverChoiceName (rung));
            const juce::String technique (
                YouKnowAudioProcessor::vcfSolverChoiceTechnique (rung));
            expect (! name.containsIgnoreCase ("RK4")
                        && ! name.containsIgnoreCase ("Merson")
                        && ! name.contains ("x1") && ! name.contains ("x2"),
                    "a VCF Solver menu name leaks the numerical method");
            expect (technique.containsIgnoreCase ("evaluations")
                        && (technique.containsIgnoreCase ("RK4")
                            || technique.containsIgnoreCase ("Merson")),
                    "a VCF Solver technique string does not name its tableau");
        }
        // The engine's own default stays the reference kernel, whatever the
        // plug-in ships. Every frozen fingerprint and work-counter contract
        // depends on that separation.
        expect (youknow::EngineParameters {}.vcfSolverMode
                    == youknow::VcfSolverMode::MersonHalfSteps,
                "the engine's own solver default is no longer the reference "
                "Merson kernel");
        expect (auParameters.size() >= 6
                    && auParameters[44] == vcfSolver,
                "VCF Solver moved from its appended Audio Unit position");
        expect (! vcfSolver->isAutomatable(),
                "VCF Solver is offered to the host as automatable");
        const auto* choice = dynamic_cast<const juce::AudioParameterChoice*> (
            vcfSolver);
        expect (choice != nullptr && choice->choices.size() == 3
                    && choice->choices[0] == "Max"
                    && choice->choices[1] == "High"
                    && choice->choices[2] == "Normal",
                "the VCF Solver three-choice ordinal contract changed");
    }
    if (const auto* aging = processor.parameters.getParameter (parameters::aging))
    {
        const auto& range = aging->getNormalisableRange();
        expect (std::abs (aging->convertFrom0to1 (aging->getDefaultValue())
                         - (range.start + range.end) * 0.5f) < 1.0e-6f,
                "Aging no longer defaults to the midpoint of its actual range");
        expect (aging->getVersionHint() == 7,
                "Aging was not appended after every shipped AU layout");
        expect (auParameters.size() >= 5
                    && auParameters[45] == aging,
                "Aging moved from its appended Audio Unit position");
    }
    for (const auto* id : { parameters::pitchBend, parameters::modulation })
        if (const auto* parameter = processor.parameters.getParameter (id))
        {
            expect (parameter->getVersionHint() == 8,
                    std::string (id) + " was not appended after Aging in Audio Units");
            expect (auParameters.size() >= 4
                        && (auParameters[46] == parameter
                            || auParameters[47] == parameter),
                    std::string (id) + " did not retain its historical AU position");
        }
    for (const auto* id : { parameters::outputSelector, parameters::outputLoad })
        if (const auto* parameter = processor.parameters.getParameter (id))
        {
            expect (parameter->getVersionHint() == 9 && !parameter->isAutomatable(),
                    std::string (id) + " has the wrong AU or automation policy");
            expect (auParameters.size() >= 2
                        && (auParameters[48] == parameter
                            || auParameters[49] == parameter),
                    std::string (id) + " was not appended after historical AU parameters");
        }
}

void testParameterTextRoundTrips()
{
    YouKnowAudioProcessor processor;

    // Panel positions that stand for a time or a frequency must display the
    // value the modelled circuit produces, not the slider's own travel.
    const auto textFor = [&processor] (const char* id, float value) {
        auto* parameter = processor.parameters.getParameter (id);
        return parameter != nullptr
                   ? parameter->getText (parameter->convertTo0to1 (value), 64)
                   : juce::String();
    };

    expect (textFor (parameters::attack, 0.0f) == "4 ms",
            "the shortest attack does not show its one-pass duration");
    expect (textFor (parameters::decay, 1.0f).contains ("s"),
            "the longest decay is not shown in seconds");
    expect (textFor (parameters::cutoff, 1.0f).contains ("kHz"),
            "a wide-open filter is not shown in kilohertz");
    expect (textFor (parameters::lfoRate, 0.0f).contains ("Hz"),
            "the modulation rate is not shown in hertz");
    expect (textFor (parameters::portamento, 0.0f) == "OFF",
            "portamento at rest is not shown as switched off");
    expect (textFor (parameters::portamento, 1.0f).contains ("/oct"),
            "portamento is not shown per octave");
    expect (textFor (parameters::masterTune, -50.0f) == "-50.0 ct"
                && textFor (parameters::masterTune, 12.3f) == "+12.3 ct",
            "Master Tune does not use the compact signed-cents display");
    if (auto* tune = processor.parameters.getParameter (parameters::masterTune))
    {
        const float parsed = tune->convertFrom0to1 (
            tune->getValueForText ("+12.3 ct"));
        expect (std::abs (parsed - 12.3f) < 0.051f,
                "Master Tune cannot parse the compact cents display");
    }
}

void testDisplayedParameterTextIsStableWhenReentered()
{
    YouKnowAudioProcessor processor;
    for (const auto* parameter : processor.getParameters())
        for (const int divisions : { 127, 255, 1000 })
            for (int step = 0; step <= divisions; ++step)
            {
                const auto text = parameter->getText (
                    static_cast<float> (step) / static_cast<float> (divisions), 1024);
                const auto parsed = parameter->getValueForText (text);
                const auto repeated = parameter->getText (parsed, 1024);
                if (! std::isfinite (parsed) || parsed < 0.0f || parsed > 1.0f
                    || repeated != text)
                {
                    expect (false, parameter->getName (128).toStdString()
                        + " changes when its displayed value is re-entered: "
                        + text.toStdString() + " -> " + repeated.toStdString());
                    break;
                }
            }
}

void testProcessingProducesSound()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    expect (processor.getOriginalPerformanceModeForTest(),
            "a fresh prepared processor did not select Original performance timing");

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, midi);

    renderBlocks (processor, buffer, 40);
    expect (bufferIsFinite (buffer), "the processor emitted a non-finite sample");
    expect (bufferPeak (buffer) > 0.001f, "a held note produced silence");
    expect (processor.getActiveVoiceCount() == 1, "one held key is not one voice");
    expect (processor.isEngineReady(), "the engine did not report itself ready");

    // Note off, then long enough for the release and the delay lines to settle.
    juce::MidiBuffer off;
    off.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    buffer.clear();
    processor.processBlock (buffer, off);
    renderBlocks (processor, buffer, 400);
    expect (processor.getActiveVoiceCount() == 0, "the voice never released");

    processor.releaseResources();
}

void testVariableHostBlockSizesPreserveTheTimeline()
{
    constexpr auto hostBlocks = std::to_array<int> ({ 0, 1, 17, 64, 65, 257, 1024 });
    constexpr auto otherBlocks = std::to_array<int> ({ 31, 2, 511, 7, 877 });
    constexpr int timelineSamples = 1428;

    struct Event
    {
        int sample;
        juce::MidiMessage message;
    };
    const auto events = std::to_array<Event> ({
        { 0,    juce::MidiMessage::noteOn (1, 60, 1.0f) },
        { 1,    juce::MidiMessage::noteOn (1, 64, 1.0f) },
        { 17,   juce::MidiMessage::noteOff (1, 60) },
        { 18,   juce::MidiMessage::noteOff (1, 64) },
        { 81,   juce::MidiMessage::noteOn (1, 67, 1.0f) },
        { 82,   juce::MidiMessage::noteOff (1, 67) },
        { 146,  juce::MidiMessage::noteOn (1, 72, 1.0f) },
        { 147,  juce::MidiMessage::noteOff (1, 72) },
        { 403,  juce::MidiMessage::noteOn (1, 55, 1.0f) },
        { 404,  juce::MidiMessage::noteOn (1, 59, 1.0f) },
        { 1427, juce::MidiMessage::noteOff (1, 55) }
    });

    const auto render = [&] (const auto& blocks)
    {
        YouKnowAudioProcessor processor;
        setParameterValue (processor, parameters::quality, 0.0f);
        setParameterValue (processor, parameters::calibration, 0.0f);
        setParameterValue (processor, parameters::chorusNoise, 0.0f);
        setParameterValue (processor, parameters::attack, 0.0f);
        setParameterValue (processor, parameters::sustain, 1.0f);
        setParameterValue (processor, parameters::release, 0.0f);
        processor.setPlayConfigDetails (0, 2, sampleRate, 64);
        processor.prepareToPlay (sampleRate, 64);

        juce::AudioBuffer<float> timeline (2, timelineSamples);
        timeline.clear();
        int rendered = 0;
        for (const int samples : blocks)
        {
            juce::AudioBuffer<float> block (2, samples);
            juce::MidiBuffer midi;
            for (const auto& event : events)
                if (event.sample >= rendered && event.sample < rendered + samples)
                    midi.addEvent (event.message, event.sample - rendered);

            // A synth owns both output channels. Seed them with NaNs so this
            // timeline test also proves every MIDI-split render span is
            // overwritten without relying on a processor-side pre-clear.
            if (samples > 0)
                for (int channel = 0; channel < block.getNumChannels(); ++channel)
                    std::fill_n (block.getWritePointer (channel), samples,
                                 std::numeric_limits<float>::quiet_NaN());
            processor.processBlock (block, midi);
            expect (bufferIsFinite (block),
                    "a variable-size host block emitted a non-finite sample");
            expect (midi.isEmpty(),
                    "the instrument passed input MIDI through to the host");
            for (int channel = 0; channel < timeline.getNumChannels(); ++channel)
                timeline.copyFrom (channel, rendered, block, channel, 0, samples);
            rendered += samples;
        }
        expect (rendered == timelineSamples,
                "the host-block fixture did not render its complete timeline");
        processor.releaseResources();
        return timeline;
    };

    const auto hostTimeline = render (hostBlocks);
    const auto otherTimeline = render (otherBlocks);
    expect (bufferPeak (hostTimeline) > 0.001f,
            "the variable-size host-block fixture produced silence");
    expect (maximumBufferDifference (hostTimeline, otherTimeline) == 0.0f,
            "audio changed when the same MIDI timeline used another block partition");
}

struct NoteTimelineEvent
{
    int sample;
    juce::MidiMessage message;
};

// The serial voice engine intentionally counts genuinely overlapping presses
// of the same pitch. Host event ordering at a shared note boundary must not
// accidentally turn two adjacent notes into that legato case.
juce::AudioBuffer<float> renderNoteOrderingTimeline (
    const std::vector<NoteTimelineEvent>& events, KeyMode mode, int voices,
    const std::string& context)
{
    constexpr int timelineSamples = 3072;
    YouKnowAudioProcessor processor;
    // Direct normalizes adjacent host events and permits 1..16 voices.
    // Original intentionally preserves DIN arrival order and six-card limits.
    setParameterValue (processor, parameters::originalPerformance, 0.0f);
    setParameterValue (processor, parameters::quality, 0.0f);
    setParameterValue (processor, parameters::calibration, 0.0f);
    setParameterValue (processor, parameters::chorusNoise, 0.0f);
    setParameterValue (processor, parameters::polyphony, static_cast<float> (voices));
    setParameterValue (processor, parameters::poly1, poly1Engaged (mode) ? 1.0f : 0.0f);
    setParameterValue (processor, parameters::poly2, poly2Engaged (mode) ? 1.0f : 0.0f);
    setParameterValue (processor, parameters::velocity, 1.0f);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::decay, 0.1f);
    setParameterValue (processor, parameters::sustain, 0.7f);
    setParameterValue (processor, parameters::release, 0.0f);
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    juce::AudioBuffer<float> timeline (2, timelineSamples);
    juce::AudioBuffer<float> block (2, blockSize);
    for (int start = 0; start < timelineSamples; start += blockSize)
    {
        juce::MidiBuffer midi;
        for (const auto& event : events)
            if (event.sample >= start && event.sample < start + blockSize)
                midi.addEvent (event.message, event.sample - start);
        block.clear();
        processor.processBlock (block, midi);
        expect (bufferIsFinite (block), context + " emitted a non-finite sample");
        expect (midi.isEmpty(), context + " passed MIDI to the host");
        for (int channel = 0; channel < 2; ++channel)
            timeline.copyFrom (channel, start, block, channel, 0, blockSize);
    }

    // Reflect any program barrier before shortening its release, so the MIDI
    // tone shadow cannot override the final key-count check's short tail.
    // Do not send a panic, which would conceal a stuck key.
    processor.flushPendingMidiEvents();
    setParameterValue (processor, parameters::release, 0.0f);
    for (int tail = 0; tail < 32 && processor.getActiveVoiceCount() != 0; ++tail)
        renderBlocks (processor, block, 1);
    expect (processor.getActiveVoiceCount() == 0,
            context + " left a voice held after its final Note Off");
    processor.releaseResources();
    return timeline;
}

void testAdjacentMidiNotesAreIndependentOfSameSampleInsertionOrder()
{
    for (const auto mode : { KeyMode::Poly1, KeyMode::Poly2, KeyMode::Unison })
        for (const int voices : { 1, 6, 16 })
            for (const bool differentChord : { false, true })
                for (const int offset : { 0, 37 })
                {
                    // Exercise explicit Note Off and MIDI's zero-velocity Note
                    // On encoding at both sample zero and inside a host block.
                    const bool zeroVelocityOff = offset != 0;
                    const auto off = [zeroVelocityOff] (int note)
                    {
                        return zeroVelocityOff
                            ? juce::MidiMessage::noteOn (1, note, 0.0f)
                            : juce::MidiMessage::noteOff (1, note);
                    };
                    const auto makeEvents = [&] (bool onFirst)
                    {
                        std::vector<NoteTimelineEvent> events;
                        const int chordSize = differentChord ? voices : 1;
                        for (int note = 0; note < chordSize; ++note)
                            events.push_back ({ 0, juce::MidiMessage::noteOn (
                                1, 36 + note, 0.2f) });
                        for (int boundary = 1; boundary <= 2; ++boundary)
                        {
                            const int previousRoot = differentChord
                                ? 36 + (boundary - 1) * 24 : 36;
                            const int nextRoot = differentChord
                                ? 36 + boundary * 24 : 36;
                            const int sample = boundary * blockSize + offset;
                            const auto addOffs = [&]
                            {
                                for (int note = 0; note < chordSize; ++note)
                                    events.push_back ({ sample, off (previousRoot + note) });
                            };
                            const auto addOns = [&]
                            {
                                for (int note = 0; note < chordSize; ++note)
                                    events.push_back ({ sample, juce::MidiMessage::noteOn (
                                        1, nextRoot + note, boundary == 1 ? 0.95f : 0.4f) });
                            };
                            if (onFirst) { addOns(); addOffs(); }
                            else         { addOffs(); addOns(); }
                        }
                        const int finalRoot = differentChord ? 84 : 36;
                        for (int note = 0; note < chordSize; ++note)
                            events.push_back ({ 3 * blockSize + offset,
                                                off (finalRoot + note) });
                        return events;
                    };
                    const std::string context = "adjacent MIDI mode "
                        + std::to_string (static_cast<int> (mode)) + ", "
                        + std::to_string (voices) + " voices, "
                        + (differentChord ? "different chords, " : "same pitch, ")
                        + (offset == 0 ? "block boundary" : "inside block / velocity-zero off");
                    const auto offFirst = renderNoteOrderingTimeline (
                        makeEvents (false), mode, voices, context + " / off first");
                    const auto onFirst = renderNoteOrderingTimeline (
                        makeEvents (true), mode, voices, context + " / on first");
                    expect (bufferPeak (offFirst) > 0.001f,
                            context + " fixture produced silence");
                    expect (maximumBufferDifference (offFirst, onFirst) == 0.0f,
                            context + " changed attack, velocity or pitch with insertion order");
                }
}

void testMidiNoteOrderingPreservesOverlapsAndZeroLengthNotes()
{
    for (const auto mode : { KeyMode::Poly1, KeyMode::Poly2, KeyMode::Unison })
    {
        const std::vector<NoteTimelineEvent> reference {
            { 0, juce::MidiMessage::noteOn (1, 60, 0.2f) },
            { 1536, juce::MidiMessage::noteOff (1, 60) }
        };
        const std::vector<NoteTimelineEvent> overlapping {
            { 0, juce::MidiMessage::noteOn (1, 60, 0.2f) },
            { 511, juce::MidiMessage::noteOn (1, 60, 0.95f) },
            { 512, juce::MidiMessage::noteOff (1, 60) },
            { 1536, juce::MidiMessage::noteOff (1, 60) }
        };
        const std::string context = "overlapping MIDI mode "
            + std::to_string (static_cast<int> (mode));
        const auto expected = renderNoteOrderingTimeline (reference, mode, 6, context);
        const auto actual = renderNoteOrderingTimeline (overlapping, mode, 6, context);
        expect (maximumBufferDifference (expected, actual) == 0.0f,
                context + " retriggered a genuine one-sample overlap");

        // An initially unheld on/off pair has no older press to close. Sorting
        // every Note Off ahead of every Note On would strand this key down.
        renderNoteOrderingTimeline ({
            { 37, juce::MidiMessage::noteOn (1, 64, 0.8f) },
            { 37, juce::MidiMessage::noteOff (1, 64) }
        }, mode, 6, context + " / zero-length note");

        // Only one of these two offs belongs to the key held before this run.
        // The second off must still close the extra same-timestamp press.
        const std::vector<NoteTimelineEvent> extraPair {
            { 0, juce::MidiMessage::noteOn (1, 60, 0.2f) },
            { 512, juce::MidiMessage::noteOn (1, 60, 0.8f) },
            { 512, juce::MidiMessage::noteOff (1, 60) },
            { 512, juce::MidiMessage::noteOn (1, 60, 0.4f) },
            { 512, juce::MidiMessage::noteOff (1, 60) },
            { 1536, juce::MidiMessage::noteOff (1, 60) }
        };
        auto orderedPair = extraPair;
        std::swap (orderedPair[1], orderedPair[2]);
        const auto ordered = renderNoteOrderingTimeline (orderedPair, mode, 6, context);
        const auto reordered = renderNoteOrderingTimeline (extraPair, mode, 6, context);
        expect (maximumBufferDifference (ordered, reordered) == 0.0f,
                context + " reordered more offs than the previously held press count");
    }
}

void testNonNoteMidiEventsAreBarriersToNoteReordering()
{
    const std::array<juce::uint8, 3> foreignSysEx { 0x7d, 0x01, 0x02 };
    const auto barriers = std::to_array<juce::MidiMessage> ({
        juce::MidiMessage::controllerEvent (1, 100, 0),
        juce::MidiMessage::controllerEvent (1, 64, 127),
        juce::MidiMessage::allSoundOff (1),
        juce::MidiMessage::programChange (1, 2),
        juce::MidiMessage::createSysExMessage (
            foreignSysEx.data(), static_cast<int> (foreignSysEx.size()))
    });
    for (std::size_t index = 0; index < barriers.size(); ++index)
    {
        // The duplicate press is still held when the barrier arrives; its off
        // after the barrier cannot jump back and retrigger the original note.
        const std::vector<NoteTimelineEvent> reference {
            { 0, juce::MidiMessage::noteOn (1, 60, 0.2f) },
            { 512, barriers[index] },
            { 1024, juce::MidiMessage::noteOn (1, 67, 0.6f) },
            { 1536, juce::MidiMessage::noteOff (1, 60) },
            { 1536, juce::MidiMessage::noteOff (1, 67) },
            { 2048, juce::MidiMessage::controllerEvent (1, 64, 0) }
        };
        const std::vector<NoteTimelineEvent> duplicate {
            { 0, juce::MidiMessage::noteOn (1, 60, 0.2f) },
            { 512, juce::MidiMessage::noteOn (1, 60, 0.95f) },
            { 512, barriers[index] },
            { 512, juce::MidiMessage::noteOff (1, 60) },
            { 1024, juce::MidiMessage::noteOn (1, 67, 0.6f) },
            { 1536, juce::MidiMessage::noteOff (1, 60) },
            { 1536, juce::MidiMessage::noteOff (1, 67) },
            { 2048, juce::MidiMessage::controllerEvent (1, 64, 0) }
        };
        const auto context = "non-note MIDI barrier " + std::to_string (index);
        const auto expected = renderNoteOrderingTimeline (
            reference, KeyMode::Poly1, 6, context);
        const auto actual = renderNoteOrderingTimeline (
            duplicate, KeyMode::Poly1, 6, context);
        expect (maximumBufferDifference (expected, actual) == 0.0f,
                context + " allowed a Note Off to cross a non-note event");
    }
}

void testZeroFrameMidiNoteOrderingKeepsOriginalTimestamps()
{
    const auto render = [] (int scenario)
    {
        YouKnowAudioProcessor processor;
        // Test Direct's host-order normalization at the zero-frame boundary.
        setParameterValue (processor, parameters::originalPerformance, 0.0f);
        setParameterValue (processor, parameters::quality, 0.0f);
        setParameterValue (processor, parameters::calibration, 0.0f);
        setParameterValue (processor, parameters::chorusNoise, 0.0f);
        setParameterValue (processor, parameters::velocity, 1.0f);
        setParameterValue (processor, parameters::release, 0.0f);
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);

        juce::AudioBuffer<float> block (2, blockSize);
        juce::MidiBuffer start;
        start.addEvent (juce::MidiMessage::noteOn (1, 60, 0.2f), 0);
        block.clear();
        processor.processBlock (block, start);
        renderBlocks (processor, block, 1);

        juce::AudioBuffer<float> noFrames (2, 0);
        juce::MidiBuffer zeroFrameMidi;
        if (scenario != 1)
        {
            const auto on = juce::MidiMessage::noteOn (1, 60, 0.95f);
            const auto off = juce::MidiMessage::noteOff (1, 60);
            if (scenario == 3)
            {
                zeroFrameMidi.addEvent (off, 37);
                zeroFrameMidi.addEvent (on, 37);
            }
            else
            {
                zeroFrameMidi.addEvent (on, 37);
                zeroFrameMidi.addEvent (off, scenario == 0 ? 38 : 37);
            }
        }
        processor.processBlock (noFrames, zeroFrameMidi);
        expect (zeroFrameMidi.isEmpty(), "a zero-frame block passed MIDI to the host");

        juce::AudioBuffer<float> result (2, blockSize * 2);
        for (int index = 0; index < 2; ++index)
        {
            renderBlocks (processor, block, 1);
            for (int channel = 0; channel < 2; ++channel)
                result.copyFrom (channel, index * blockSize, block, channel, 0, blockSize);
        }
        juce::MidiBuffer finalOff;
        finalOff.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        processor.processBlock (block, finalOff);
        for (int tail = 0; tail < 32 && processor.getActiveVoiceCount() != 0; ++tail)
            renderBlocks (processor, block, 1);
        expect (processor.getActiveVoiceCount() == 0,
                "a zero-frame note sequence left its key held");
        processor.releaseResources();
        return result;
    };

    // Different original positions retain their genuine overlap even though
    // both dispatch at sample zero in this callback. Equal original positions
    // still represent an adjacent pair and must use the normalized order.
    expect (maximumBufferDifference (render (0), render (1)) == 0.0f,
            "zero-frame clamping turned distinct timestamps into an adjacent pair");
    expect (maximumBufferDifference (render (2), render (3)) == 0.0f,
            "a zero-frame same-timestamp pair depended on insertion order");
}

void testOscilloscopeCanBeReadWhileAudioWrites()
{
    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::quality, 0.0f);
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    std::atomic<bool> start { false };
    std::atomic<bool> finished { false };
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        while (! start.load (std::memory_order_acquire))
            std::this_thread::yield();
        for (int block = 0; block < 200; ++block)
        {
            buffer.clear();
            processor.processBlock (buffer, midi);
            midi.clear();
        }
        finished.store (true, std::memory_order_release);
    });

    start.store (true, std::memory_order_release);
    std::array<float, 256> snapshot {};
    int snapshots = 0;
    bool allFinite = true;
    while (! finished.load (std::memory_order_acquire))
    {
        processor.getOscilloscopeBuffer (snapshot);
        ++snapshots;
        for (const float sample : snapshot)
            allFinite = allFinite && std::isfinite (sample);
    }
    audio.join();

    expect (snapshots > 0, "the scope concurrency fixture read no snapshots");
    expect (allFinite, "a concurrent oscilloscope snapshot was non-finite");
    processor.releaseResources();
}

void testOscilloscopeRetainsTheNewestSamplesFromLargeBlocks()
{
    constexpr int preludeSamples = 37;
    constexpr int largeSamples = 513;
    constexpr int scopeSamples = 256;

    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::quality, 0.0f);
    processor.setPlayConfigDetails (0, 2, sampleRate, largeSamples);
    processor.prepareToPlay (sampleRate, largeSamples);

    // Start from a non-zero ring position so the large-block shortcut has to
    // preserve both the retained samples and their published write index.
    juce::AudioBuffer<float> prelude (2, preludeSamples);
    juce::MidiBuffer note;
    note.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    processor.processBlock (prelude, note);

    juce::AudioBuffer<float> block (2, largeSamples);
    for (int channel = 0; channel < block.getNumChannels(); ++channel)
        std::fill_n (block.getWritePointer (channel), largeSamples,
                     std::numeric_limits<float>::quiet_NaN());
    juce::MidiBuffer empty;
    processor.processBlock (block, empty);

    std::array<float, scopeSamples> scope {};
    processor.getOscilloscopeBuffer (scope);
    bool exact = true;
    for (int index = 0; index < scopeSamples; ++index)
    {
        const int source = largeSamples - scopeSamples + index;
        const float expected = 0.5f * (block.getSample (0, source)
                                     + block.getSample (1, source));
        const float actual = scope[static_cast<std::size_t> (index)];
        exact = exact && std::memcmp (&actual, &expected, sizeof (expected)) == 0;
    }
    expect (exact,
            "a host block larger than the scope ring lost or reordered its newest samples");
    processor.releaseResources();
}

void testInitProgramHasHeadroomUnderASixKeyChord()
{
    // The 128 factory programs are level-checked by
    // Tools/AuditFactoryPresets, which fails if any of them peaks above
    // -1 dBFS. INIT is not in that bank but is the first sound anybody hears,
    // so it gets the same treatment here, under the same six-key stress the
    // audit score uses.
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    processor.setCurrentProgram (0);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer chord;
    for (const int note : { 48, 55, 60, 64, 67, 72 })
        chord.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, chord);

    float peak = 0.0f;
    juce::MidiBuffer empty;
    for (int block = 0; block < 800; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, empty);
        expect (bufferIsFinite (buffer), "INIT emitted a non-finite sample");
        peak = std::max (peak, bufferPeak (buffer));
    }
    expect (processor.getActiveVoiceCount() == 6,
            "the six-key INIT chord did not assign six voices");
    // -1 dBFS, the same ceiling the factory bank is held to.
    expect (peak <= 0.891251f,
            "INIT peaks at " + std::to_string (20.0 * std::log10 (peak))
                + " dBFS under a six-key chord, above the -1 dBFS ceiling the "
                  "factory bank is held to");
    expect (peak > 0.01f, "the six-key INIT chord produced near-silence");

    processor.releaseResources();
}

void testReportedDspLatencyIsForwardedForEveryNumericalPath()
{
    struct Configuration
    {
        double rate;
        int requestedFactor;
        int expectedFactor;
    };
    // Every rung of the ladder against every rate class it behaves differently
    // at. A request is a ceiling, never a floor: the applied factor is the
    // smaller of what was asked for and what the host rate still needs, which
    // is why the 192 kHz row runs at 1x whatever is selected. The reported
    // latency is the longest path's for all of them, so no selection makes the
    // host renegotiate its compensation.
    constexpr std::array<Configuration, 12> configurations {{
        { 44100.0, 4, 4 },  { 44100.0, 2, 2 },  { 44100.0, 1, 1 },
        { 48000.0, 4, 4 },  { 48000.0, 2, 2 },  { 48000.0, 1, 1 },
        { 96000.0, 4, 2 },  { 96000.0, 2, 2 },  { 96000.0, 1, 1 },
        { 192000.0, 4, 1 }, { 192000.0, 2, 1 }, { 192000.0, 1, 1 }
    }};

    for (const auto& configuration : configurations)
    {
        const auto where =
            std::to_string (static_cast<int> (configuration.rate)) + " Hz, "
            + std::to_string (configuration.requestedFactor) + "x requested";
        YouKnowAudioProcessor processor;
        setParameterValue (
            processor, parameters::quality,
            static_cast<float> (
                YouKnowAudioProcessor::choiceForOversamplingFactor (
                    configuration.requestedFactor)));
        processor.setPlayConfigDetails (0, 2, configuration.rate, blockSize);
        processor.prepareToPlay (configuration.rate, blockSize);
        expect (processor.getOversamplingFactorForDisplay()
                    == configuration.expectedFactor,
                "the processor selected the wrong numerical path at " + where);
        const int expectedLatency = configuration.rate >= 176400.0 ? 41 : 120;
        expect (processor.getLatencySamples() == expectedLatency,
                "the processor did not forward the fixed product DSP latency at "
                    + where);
        processor.releaseResources();
    }
}

void testShortNoteInsideOneBlockIsHeard()
{
    // A note that opens and closes inside a single buffer must still sound.
    // Dispatching a block's MIDI at its boundary would apply both events before
    // any audio was rendered and lose the note entirely.
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60), blockSize - 1);
    buffer.clear();
    processor.processBlock (buffer, midi);

    expect (bufferPeak (buffer) > 0.0f,
            "a note contained inside one block produced no audio at all");

    // The two events must also land where they were timed: an event at the end
    // of the block cannot affect the start of it.
    juce::AudioBuffer<float> late (2, blockSize);
    juce::MidiBuffer lateMidi;
    lateMidi.addEvent (juce::MidiMessage::noteOn (1, 72, 1.0f), blockSize - 2);
    late.clear();
    processor.releaseResources();
    processor.prepareToPlay (sampleRate, blockSize);
    processor.processBlock (late, lateMidi);

    const float timingFloor = idleNoiseFloor ([] (YouKnowAudioProcessor& reference)
    {
        setParameterValue (reference, parameters::attack, 0.0f);
        setParameterValue (reference, parameters::sustain, 1.0f);
        setParameterValue (reference, parameters::release, 0.0f);
    }, 4);

    float earlyPeak = 0.0f;
    for (int index = 0; index < blockSize / 2; ++index)
        earlyPeak = std::max (earlyPeak, std::abs (late.getSample (0, index)));
    expect (earlyPeak <= timingFloor,
            "an event timed at the end of a block was applied at its start");

    processor.releaseResources();
}

void testUiKeyboardPressAndReleaseIsHeard()
{
    // The on-screen keyboard's events carry no sample position, so they are
    // applied at the block boundary. A press and its release arriving in the
    // same drain -- which is what happens after the audio thread has been held
    // up -- would then cancel before anything was rendered.
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);

    processor.keyboardState.noteOn (1, 60, 1.0f);
    processor.keyboardState.noteOff (1, 60, 0.0f);
    // Hosts may make MIDI-only callbacks while preparing the next audio
    // block. Those must not consume both edges of a GUI tap without sound.
    juce::AudioBuffer<float> noFrames (2, 0);
    juce::MidiBuffer noMidi;
    processor.processBlock (noFrames, noMidi);
    processor.processBlock (noFrames, noMidi);

    float peak = 0.0f;
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    for (int block = 0; block < 4; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, midi);
        peak = std::max (peak, bufferPeak (buffer));
    }

    const float idleFloor = idleNoiseFloor ([] (YouKnowAudioProcessor& reference) {
        setParameterValue (reference, parameters::attack, 0.0f);
        setParameterValue (reference, parameters::sustain, 1.0f);
        setParameterValue (reference, parameters::release, 0.0f);
    }, 4);
    expect (peak > 2.0f * idleFloor,
            "a keyboard press and release in one drain produced no audio at all");
    for (const bool hostReset : { false, true })
    {
        processor.keyboardState.noteOn (1, 67, 0.8f);
        if (hostReset)
            processor.reset();
        else
            processor.requestPanic();
        processor.processBlock (noFrames, noMidi);
        renderBlocks (processor, buffer, 4);
        expect (processor.getActiveVoiceCount() == 0,
                "a zero-frame panic or reset failed to discard queued UI notes");
        processor.keyboardState.noteOff (1, 67, 0.0f);
        processor.keyboardState.noteOn (1, 67, 0.8f);
        renderBlocks (processor, buffer, 4);
        expect (processor.getActiveVoiceCount() == 1,
                "a zero-frame panic or reset blocked a newer UI press");
        processor.keyboardState.noteOff (1, 67, 0.0f);
        renderBlocks (processor, buffer, 32);
        expect (processor.getActiveVoiceCount() == 0,
                "a late key-up after zero-frame panic or reset stranded a note");
    }
    processor.releaseResources();
}

void testUiKeyboardDuplicatePressesBalanceTheirRelease()
{
    // JUCE's mouse and computer-key handlers can both press one pitch, but
    // MidiKeyboardState stores a bit and emits just one subsequent release.
    // The UI adapter must not forward those as two counted host-MIDI presses.
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    processor.keyboardState.noteOn (1, 60, 1.0f);
    processor.keyboardState.noteOn (1, 60, 0.7f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    renderBlocks (processor, buffer, 4);
    expect (processor.getActiveVoiceCount() == 1,
            "duplicate UI presses did not reach their single physical key");

    // An actual host note of the same pitch is a separate owner and still
    // needs its own release after the keyboard's single bit goes low.
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (2, 60, 0.8f), 0);
    processor.processBlock (buffer, midi);
    processor.keyboardState.noteOff (1, 60, 0.0f);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 1,
            "the UI release lifted an overlapping external MIDI press");
    midi.addEvent (juce::MidiMessage::noteOff (2, 60), 0);
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 0,
            "mouse/computer-key overlap left a voice held after both owners released");
    processor.releaseResources();
}

void testUiKeyboardChannelsKeepIndependentSamePitchOwners()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    processor.keyboardState.noteOn (1, 60, 0.8f);
    processor.keyboardState.noteOn (16, 60, 0.8f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (3, 60, 0.8f), 0);
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 4);
    processor.keyboardState.noteOff (1, 60, 0.0f);
    renderBlocks (processor, buffer, 4);
    midi.addEvent (juce::MidiMessage::noteOff (3, 60), 0);
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 1,
            "UI channel 1 or external MIDI released UI channel 16's same-pitch owner");
    processor.keyboardState.noteOff (16, 60, 0.0f);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 0,
            "separate UI channels did not balance their same-pitch releases");
    processor.releaseResources();
}

void testMidiGlobalReleaseRetiresUiOwnership()
{
    for (const int controller : { 120, 123, 124, 125, 126, 127 })
    {
        YouKnowAudioProcessor processor;
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        setParameterValue (processor, parameters::attack, 0.0f);
        setParameterValue (processor, parameters::sustain, 1.0f);
        setParameterValue (processor, parameters::release, 0.0f);
        processor.keyboardState.noteOn (1, 60, 0.8f);
        juce::AudioBuffer<float> buffer (2, blockSize);
        renderBlocks (processor, buffer, 4);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::controllerEvent (1, controller, 0), 0);
        midi.addEvent (juce::MidiMessage::noteOn (2, 60, 0.8f), 1);
        processor.processBlock (buffer, midi);
        processor.keyboardState.noteOff (1, 60, 0.0f);
        renderBlocks (processor, buffer, 32);
        expect (processor.getActiveVoiceCount() == 1,
                "a pre-CC" + std::to_string (controller)
                    + " UI owner released a newer external same-pitch note");
        midi.addEvent (juce::MidiMessage::noteOff (2, 60), 0);
        processor.processBlock (buffer, midi);
        renderBlocks (processor, buffer, 32);
        expect (processor.getActiveVoiceCount() == 0,
                "a global MIDI release left an unbalanced same-pitch owner");
        processor.releaseResources();
    }
}

void testDroppedUiPressCannotReleaseAnExternalMidiNote()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
    processor.processBlock (buffer, midi);

    // A stalled callback lets a long UI backlog fill the bounded queue.
    // The next UI press is dropped, while its release is kept for recovery.
    for (int press = 0; press < 64; ++press)
    {
        processor.keyboardState.noteOn (1, 36, 0.8f);
        processor.keyboardState.noteOff (1, 36, 0.0f);
    }
    processor.keyboardState.noteOn (1, 60, 0.8f);
    processor.keyboardState.noteOff (1, 60, 0.0f);
    renderBlocks (processor, buffer, 160);
    expect (processor.getActiveVoiceCount() == 1,
            "a release for a dropped UI press cut the host's same-pitch note");
    midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 0,
            "UI overflow recovery left a key held after the host release");
    processor.releaseResources();
}

void testDeferredKeyboardResetBalancesANewerUiPress()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    processor.reset();

    // This new press arrives after the audio-thread reset, but before its
    // deferred message-thread keyboard cleanup. A bare state.reset() loses
    // the bit without notifying the engine and suppresses its later key-up.
    processor.keyboardState.noteOn (1, 60, 0.8f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (2, 60, 0.8f), 0);
    processor.processBlock (buffer, midi);
    for (int attempt = 0; attempt < 40
         && processor.keyboardState.isNoteOn (1, 60); ++attempt)
    {
        juce::Thread::sleep (5);
        juce::Timer::callPendingTimersSynchronously();
    }
    expect (! processor.keyboardState.isNoteOn (1, 60),
            "deferred keyboard cleanup did not run in the reset fixture");
    processor.keyboardState.noteOff (1, 60, 0.0f); // Actual later physical key-up.
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 1,
            "deferred keyboard cleanup released the external same-pitch owner");
    midi.addEvent (juce::MidiMessage::noteOff (2, 60), 0);
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 0,
            "deferred keyboard reset stranded a newer UI press after its key-up");
    processor.releaseResources();
}

void testUiKeyboardUsesNativeContactsAndRetainsExtendedKeys()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    expect (processor.getOriginalPerformanceModeForTest(),
            "native keyboard fixture starts in the shipping Original mode");
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    processor.keyboardState.noteOn (1, 60, 0.8f);
    renderBlocks (processor, buffer, 4);
    const auto& nativeRam = processor.getOriginalPerformanceForTest().state().assigner.ram;
    expect (processor.getActiveVoiceCount() == 1
                && (nativeRam[0x53] & 1u) != 0
                && (nativeRam[0x46] & 1u) == 0
                && processor.getOriginalPerformanceForTest().pending() == 0,
            "the local C4 key reaches A5's physical contact history without inventing DIN input");
    processor.keyboardState.noteOff (1, 60, 0.0f);
    renderBlocks (processor, buffer, 32);
    expect (processor.getActiveVoiceCount() == 0 && (nativeRam[0x53] & 1u) == 0,
            "the local C4 release clears its actual contact and voice");

    // MidiKeyboardState is public even though the editor exposes36..96.
    // Keep its wider programmatic range on the prior DIN octave-folding
    // adapter, rather than ignoring keys or inventing extra physical wiring.
    for (const int note : { 12, 108 })
    {
        processor.keyboardState.noteOn (1, note, 0.8f);
        renderBlocks (processor, buffer, 4);
        const auto& ram = processor.getOriginalPerformanceForTest().state().assigner.ram;
        bool localContact = false;
        for (unsigned i = 0; i < 8; ++i) localContact |= ram[0x50 + i] != 0;
        const unsigned folded = static_cast<unsigned> ((note == 12 ? 24 : note) - 12);
        expect (processor.getActiveVoiceCount() == 1 && ! localContact
                    && (ram[0x40 + folded / 8] & (1u << (folded % 8))) != 0,
                "a programmatic key beyond the61-key span retains the Original DIN pitch adapter");
        processor.keyboardState.noteOff (1, note, 0.0f);
        renderBlocks (processor, buffer, 32);
        expect (processor.getActiveVoiceCount() == 0,
                "an extended local key balances its retained DIN release");
    }
    processor.releaseResources();
}

void testTimingModeSwitchRetiresOldUiKeyOwnership()
{
    for (const bool startsOriginal : { false, true })
        for (const int note : { 60, 24 })
        {
            YouKnowAudioProcessor processor;
            setParameterValue (processor, parameters::originalPerformance,
                               startsOriginal ? 1.0f : 0.0f);
            processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
            processor.prepareToPlay (sampleRate, blockSize);
            setParameterValue (processor, parameters::attack, 0.0f);
            setParameterValue (processor, parameters::sustain, 1.0f);
            setParameterValue (processor, parameters::release, 0.0f);
            juce::AudioBuffer<float> buffer (2, blockSize);
            processor.keyboardState.noteOn (1, note, 0.8f);
            renderBlocks (processor, buffer, 4);
            expect (processor.getActiveVoiceCount() == 1,
                    "the timing-switch fixture first sounds its local key");

            setParameterValue (processor, parameters::originalPerformance,
                               startsOriginal ? 0.0f : 1.0f);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (2, note, 0.8f), 0);
            processor.processBlock (buffer, midi);
            processor.keyboardState.noteOff (1, note, 0.0f);
            renderBlocks (processor, buffer, 32);
            expect (processor.getOriginalPerformanceModeForTest() != startsOriginal
                        && processor.getActiveVoiceCount() == 1,
                    "an old UI key-up across a timing reset cannot release a new host owner");
            midi.addEvent (juce::MidiMessage::noteOff (2, note), 0);
            processor.processBlock (buffer, midi);
            renderBlocks (processor, buffer, 32);
            expect (processor.getActiveVoiceCount() == 0,
                    "the post-switch host owner releases without a stranded local contact");
            processor.releaseResources();
        }
}

void testMalformedChannelMessagesAreIgnored()
{
    // MidiBuffer retains a truncated channel message; MidiMessage's status
    // accessors assume its bytes are complete. Validate the adapter's raw
    // view before constructing such a message or normalising a note run.
    const std::array malformed {
        std::vector<juce::uint8> { 0x80, 60 },
        std::vector<juce::uint8> { 0x90, 60 },
        std::vector<juce::uint8> { 0xb0, 64 },
        std::vector<juce::uint8> { 0xc0 },
        std::vector<juce::uint8> { 0xe0, 0 },
        std::vector<juce::uint8> { 0x90, 60, 0x80 },
        std::vector<juce::uint8> { 0xb0, 123, 0x80 },
        std::vector<juce::uint8> { 0xc0, 0x80 },
        std::vector<juce::uint8> { 0xe0, 0xff, 0x7f }
    };
    for (std::size_t index = 0; index < malformed.size(); ++index)
    {
        YouKnowAudioProcessor actual, reference;
        for (auto* processor : { &actual, &reference })
        {
            processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
            processor->prepareToPlay (sampleRate, blockSize);
            setParameterValue (*processor, parameters::attack, 0.0f);
            setParameterValue (*processor, parameters::sustain, 1.0f);
            setParameterValue (*processor, parameters::release, 0.0f);
        }
        juce::AudioBuffer<float> actualBuffer (2, blockSize), referenceBuffer (2, blockSize);
        for (auto* processor : { &actual, &reference })
        {
            juce::MidiBuffer note;
            note.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
            processor->processBlock (processor == &actual ? actualBuffer : referenceBuffer, note);
        }
        float difference = 0.0f;
        for (int block = 0; block < 4; ++block)
        {
            juce::MidiBuffer bad, empty;
            if (block == 0)
                bad.addEvent (malformed[index].data(), static_cast<int> (malformed[index].size()), 0);
            actual.processBlock (actualBuffer, bad);
            reference.processBlock (referenceBuffer, empty);
            difference = std::max (difference,
                maximumBufferDifference (actualBuffer, referenceBuffer));
            expect (bad.isEmpty(), "malformed MIDI leaked to the host output");
        }
        expect (difference == 0.0f,
                "malformed channel message changed the instrument: fixture "
                    + std::to_string (index));
        for (auto* processor : { &actual, &reference })
        {
            juce::MidiBuffer off;
            off.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            auto& buffer = processor == &actual ? actualBuffer : referenceBuffer;
            processor->processBlock (buffer, off);
            renderBlocks (*processor, buffer, 32);
            expect (processor->getActiveVoiceCount() == 0,
                    "malformed MIDI added a phantom held press: fixture "
                        + std::to_string (index));
        }
        actual.releaseResources();
        reference.releaseResources();
    }
}

void testDeferredQualitySwitchIsNotAutomatable()
{
    // The engine holds a quality change until the output path is quiet, so an
    // automation point would not take effect where it was written.
    YouKnowAudioProcessor processor;
    const auto* parameter =
        processor.parameters.getParameter (parameters::quality);
    expect (parameter != nullptr, "the quality switch is missing");
    if (parameter != nullptr)
        expect (! parameter->isAutomatable(),
                "the deferred quality switch is offered to the host as automatable");
}

void testVcfTanhSelectorDrivesTheEngine()
{
    YouKnowAudioProcessor exact;
    YouKnowAudioProcessor hermite;
    const auto configure = [] (YouKnowAudioProcessor& processor,
                               float tanhChoice)
    {
        setParameterValue (processor, parameters::quality, 0.0f);
        setParameterValue (processor, parameters::vcfTanhMode, tanhChoice);
        setParameterValue (processor, parameters::polyphony, 1.0f);
        setParameterValue (processor, parameters::cutoff, 0.72f);
        setParameterValue (processor, parameters::resonance, 1.0f);
        setParameterValue (processor, parameters::calibration, 1.0f);
        setParameterValue (processor, parameters::chorusI, 0.0f);
        setParameterValue (processor, parameters::chorusII, 0.0f);
        setParameterValue (processor, parameters::chorusNoise, 0.0f);
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
    };
    configure (exact, 0.0f);
    configure (hermite, 1.0f);

    float peak = 0.0f;
    float maximumDifference = 0.0f;
    for (int block = 0; block < 48; ++block)
    {
        juce::AudioBuffer<float> exactAudio (2, blockSize);
        juce::AudioBuffer<float> hermiteAudio (2, blockSize);
        juce::MidiBuffer exactMidi;
        juce::MidiBuffer hermiteMidi;
        if (block == 0)
        {
            exactMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            hermiteMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        }
        exact.processBlock (exactAudio, exactMidi);
        hermite.processBlock (hermiteAudio, hermiteMidi);
        expect (bufferIsFinite (exactAudio) && bufferIsFinite (hermiteAudio),
                "a VCF tanh selector path emitted non-finite audio");
        peak = std::max ({ peak, bufferPeak (exactAudio),
                          bufferPeak (hermiteAudio) });
        maximumDifference = std::max (
            maximumDifference,
            maximumBufferDifference (exactAudio, hermiteAudio));
    }
    expect (peak > 1.0e-4f,
            "the VCF tanh selector fixture produced silence");
    expect (maximumDifference > 0.0f,
            "the VCF Tanh parameter did not reach the engine");
    exact.releaseResources();
    hermite.releaseResources();
}

void testVcfFastEarlySelectorDrivesTheEngine()
{
    YouKnowAudioProcessor hermite;
    YouKnowAudioProcessor cubic;
    const auto configure = [] (YouKnowAudioProcessor& processor,
                               float earlyChoice)
    {
        setParameterValue (processor, parameters::quality, 0.0f);
        setParameterValue (processor, parameters::vcfTanhMode, 1.0f);
        setParameterValue (processor, parameters::vcfFastEarlyMode, earlyChoice);
        setParameterValue (processor, parameters::polyphony, 1.0f);
        setParameterValue (processor, parameters::cutoff, 0.72f);
        setParameterValue (processor, parameters::resonance, 1.0f);
        setParameterValue (processor, parameters::calibration, 1.0f);
        setParameterValue (processor, parameters::chorusI, 0.0f);
        setParameterValue (processor, parameters::chorusII, 0.0f);
        setParameterValue (processor, parameters::chorusNoise, 0.0f);
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
    };
    configure (hermite, 0.0f);
    configure (cubic, 1.0f);

    float peak = 0.0f;
    float maximumDifference = 0.0f;
    for (int block = 0; block < 48; ++block)
    {
        juce::AudioBuffer<float> hermiteAudio (2, blockSize);
        juce::AudioBuffer<float> cubicAudio (2, blockSize);
        juce::MidiBuffer hermiteMidi;
        juce::MidiBuffer cubicMidi;
        if (block == 0)
        {
            hermiteMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            cubicMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        }
        hermite.processBlock (hermiteAudio, hermiteMidi);
        cubic.processBlock (cubicAudio, cubicMidi);
        expect (bufferIsFinite (hermiteAudio) && bufferIsFinite (cubicAudio),
                "a VCF Fast Early selector path emitted non-finite audio");
        peak = std::max ({ peak, bufferPeak (hermiteAudio),
                          bufferPeak (cubicAudio) });
        maximumDifference = std::max (
            maximumDifference,
            maximumBufferDifference (hermiteAudio, cubicAudio));
    }
    expect (peak > 1.0e-4f,
            "the VCF Fast Early selector fixture produced silence");
    expect (maximumDifference > 0.0f,
            "the VCF Fast Early parameter did not reach the engine");
    hermite.releaseResources();
    cubic.releaseResources();
}

void testVcfSolverSelectorDrivesTheEngine()
{
    // Every rung must reach the engine and keep the audio finite. The
    // difference between them is deliberately tiny -- the ladder exists to be
    // inaudible -- so this checks that the parameter arrives at all and that
    // the cheap rungs stay bounded, not that they diverge by any amount.
    std::array<std::unique_ptr<YouKnowAudioProcessor>,
               YouKnowAudioProcessor::vcfSolverChoiceCount> processors;
    const auto configure = [] (YouKnowAudioProcessor& processor,
                               float solverChoice)
    {
        setParameterValue (processor, parameters::quality, 0.0f);
        setParameterValue (processor, parameters::vcfSolverMode, solverChoice);
        setParameterValue (processor, parameters::polyphony, 1.0f);
        setParameterValue (processor, parameters::cutoff, 0.72f);
        setParameterValue (processor, parameters::resonance, 1.0f);
        setParameterValue (processor, parameters::calibration, 1.0f);
        setParameterValue (processor, parameters::chorusI, 0.0f);
        setParameterValue (processor, parameters::chorusII, 0.0f);
        setParameterValue (processor, parameters::chorusNoise, 0.0f);
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
    };
    for (int choice = 0;
         choice < YouKnowAudioProcessor::vcfSolverChoiceCount; ++choice)
    {
        processors[static_cast<std::size_t> (choice)] =
            std::make_unique<YouKnowAudioProcessor>();
        configure (*processors[static_cast<std::size_t> (choice)],
                   static_cast<float> (choice));
    }

    float peak = 0.0f;
    float maximumDifference = 0.0f;
    for (int block = 0; block < 48; ++block)
    {
        std::array<juce::AudioBuffer<float>,
                   YouKnowAudioProcessor::vcfSolverChoiceCount> audio;
        for (std::size_t choice = 0; choice < processors.size(); ++choice)
        {
            audio[choice].setSize (2, blockSize);
            audio[choice].clear();
            juce::MidiBuffer midi;
            if (block == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            processors[choice]->processBlock (audio[choice], midi);
            expect (bufferIsFinite (audio[choice]),
                    "a VCF solver rung emitted non-finite audio");
            peak = std::max (peak, bufferPeak (audio[choice]));
        }
        for (std::size_t choice = 1; choice < audio.size(); ++choice)
            maximumDifference = std::max (
                maximumDifference,
                maximumBufferDifference (audio[0], audio[choice]));
    }
    expect (peak > 1.0e-4f,
            "the VCF solver selector fixture produced silence");
    expect (maximumDifference > 0.0f,
            "the VCF Solver parameter did not reach the engine");
    for (auto& processor : processors)
        processor->releaseResources();
}

void testAllNotesOffReleasesAndAllSoundOffCuts()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::release, 0.75f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 16);

    juce::MidiBuffer notesOff;
    notesOff.addEvent (juce::MidiMessage::allNotesOff (1), 0);
    buffer.clear();
    processor.processBlock (buffer, notesOff);
    renderBlocks (processor, buffer, 8);
    expect (bufferPeak (buffer) > 0.001f,
            "all-notes-off cut the release instead of letting it ring");

    juce::MidiBuffer soundOff;
    soundOff.addEvent (juce::MidiMessage::allSoundOff (1), 0);
    buffer.clear();
    processor.processBlock (buffer, soundOff);
    renderBlocks (processor, buffer, 4);
    expect (processor.getActiveVoiceCount() == 0,
            "all-sound-off left a voice running");

    processor.releaseResources();
}

// "Mode messages (123 - 127) are also recognized as ALL NOTES OFF", printed
// under RECOGNIZED RECEIVE DATA in the owner's MIDI implementation chart. The
// chart's own note that the instrument "does not respond to MONO ON message"
// is why only the release is asserted here and no mode state is: the four
// numbers above 123 have no other receive-side behaviour to reproduce.
void testChannelModeMessagesReleaseLikeAllNotesOff()
{
    for (const int controller : { 124, 125, 126, 127 })
    {
        YouKnowAudioProcessor processor;
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        setParameterValue (processor, parameters::release, 0.75f);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        buffer.clear();
        processor.processBlock (buffer, midi);
        renderBlocks (processor, buffer, 16);

        juce::MidiBuffer mode;
        // MONO ON carries a channel count in its third byte; the others send
        // zero. Exercising the data byte proves the number alone decides.
        mode.addEvent (juce::MidiMessage::controllerEvent (
                           1, controller, controller == 126 ? 1 : 0), 0);
        buffer.clear();
        processor.processBlock (buffer, mode);
        renderBlocks (processor, buffer, 8);
        expect (bufferPeak (buffer) > 0.001f,
                "controller " + std::to_string (controller)
                    + " cut the release instead of letting it ring");
        expect (processor.getActiveVoiceCount() == 1,
                "controller " + std::to_string (controller)
                    + " did not leave the released note ringing");

        renderBlocks (processor, buffer, 900);
        expect (processor.getActiveVoiceCount() == 0,
                "controller " + std::to_string (controller)
                    + " did not release the note at all");

        processor.releaseResources();
    }

    // A controller the chart does not list must not move the keyboard, or the
    // branch above has been widened past the five printed mode rows.
    YouKnowAudioProcessor untouched;
    untouched.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    untouched.prepareToPlay (sampleRate, blockSize);
    setParameterValue (untouched, parameters::release, 0.75f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buffer.clear();
    untouched.processBlock (buffer, midi);
    renderBlocks (untouched, buffer, 16);

    juce::MidiBuffer unrelated;
    unrelated.addEvent (juce::MidiMessage::controllerEvent (1, 100, 0), 0);
    buffer.clear();
    untouched.processBlock (buffer, unrelated);
    renderBlocks (untouched, buffer, 900);
    expect (untouched.getActiveVoiceCount() == 1,
            "an unlisted controller released a held note");

    untouched.releaseResources();
}

// The chart's two hold rows split at zero: "hold OFF" prints a third byte of
// 0, "hold ON" prints "vvvvvvv = 1 - 127". That is not the MIDI 1.0 >= 64
// convention, and this fixture is what stops the convention being restored.
void testHoldLatchesOnAnyNonZeroValue()
{
    for (const int value : { 1, 63, 64, 127 })
    {
        YouKnowAudioProcessor processor;
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        setParameterValue (processor, parameters::release, 0.0f);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, value), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, 64, 1.0f), 1);
        buffer.clear();
        processor.processBlock (buffer, midi);
        renderBlocks (processor, buffer, 8);

        juce::MidiBuffer release;
        release.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
        buffer.clear();
        processor.processBlock (buffer, release);
        renderBlocks (processor, buffer, 20);
        expect (processor.getActiveVoiceCount() == 1,
                "hold value " + std::to_string (value)
                    + " did not hold the note");

        juce::MidiBuffer lift;
        lift.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
        buffer.clear();
        processor.processBlock (buffer, lift);
        renderBlocks (processor, buffer, 200);
        expect (processor.getActiveVoiceCount() == 0,
                "the note did not release when hold value "
                    + std::to_string (value) + " was lifted with a zero");

        processor.releaseResources();
    }
}

void testTransportOfControllers()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::release, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
    midi.addEvent (juce::MidiMessage::noteOn (1, 64, 1.0f), 1);
    buffer.clear();
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 8);

    juce::MidiBuffer release;
    release.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
    buffer.clear();
    processor.processBlock (buffer, release);
    renderBlocks (processor, buffer, 20);
    expect (processor.getActiveVoiceCount() == 1,
            "the hold controller did not hold the note");

    juce::MidiBuffer lift;
    lift.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
    buffer.clear();
    processor.processBlock (buffer, lift);
    renderBlocks (processor, buffer, 200);
    expect (processor.getActiveVoiceCount() == 0,
            "the note did not release when hold was lifted");

    processor.releaseResources();
}

// Reset All Controllers (CC 121) is not on the owner's chart, but a host or
// controller that sends it expects the hold lifted and both wheels neutral.
// The reference is the state the explicit messages reach, so the two paths
// have to render the same audio and settle on the same voices. The third
// instance receives nothing, which is what proves the reset was audible.
void testResetAllControllersLiftsHoldAndCentresTheWheels()
{
    YouKnowAudioProcessor reset;
    YouKnowAudioProcessor explicitReturn;
    YouKnowAudioProcessor untouched;
    for (auto* processor : { &reset, &explicitReturn, &untouched })
    {
        // CC121 is a Direct host convenience; this oracle compares its
        // immediate controller stores with the three explicit stores.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        setParameterValue (*processor, parameters::chorusI, 0.0f);
        setParameterValue (*processor, parameters::chorusII, 0.0f);
        setParameterValue (*processor, parameters::benderDco, 0.8f);
        setParameterValue (*processor, parameters::benderVcf, 0.65f);
        setParameterValue (*processor, parameters::benderLfo, 1.0f);
        setParameterValue (*processor, parameters::release, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> resetBuffer (2, blockSize);
    juce::AudioBuffer<float> explicitBuffer (2, blockSize);
    juce::AudioBuffer<float> untouchedBuffer (2, blockSize);
    const auto process = [&] (juce::MidiBuffer resetMidi,
                              juce::MidiBuffer explicitMidi,
                              juce::MidiBuffer untouchedMidi)
    {
        resetBuffer.clear();
        explicitBuffer.clear();
        untouchedBuffer.clear();
        reset.processBlock (resetBuffer, resetMidi);
        explicitReturn.processBlock (explicitBuffer, explicitMidi);
        untouched.processBlock (untouchedBuffer, untouchedMidi);
    };

    // Pedal down, both wheels hard over, one key held and one released
    // under the pedal.
    juce::MidiBuffer setup;
    setup.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
    setup.addEvent (juce::MidiMessage::pitchWheel (1, 16383), 0);
    setup.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);
    setup.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
    setup.addEvent (juce::MidiMessage::noteOn (1, 67, 0.8f), 1);
    process (setup, setup, setup);
    juce::MidiBuffer releaseUnderPedal;
    releaseUnderPedal.addEvent (juce::MidiMessage::noteOff (1, 67), 0);
    process (releaseUnderPedal, releaseUnderPedal, releaseUnderPedal);
    for (int block = 0; block < 8; ++block)
        process ({}, {}, {});
    for (auto* processor : { &reset, &explicitReturn, &untouched })
        expect (processor->getActiveVoiceCount() == 2,
                "the hold pedal did not keep the released key sounding");

    juce::MidiBuffer resetMidi;
    resetMidi.addEvent (juce::MidiMessage::controllerEvent (1, 121, 0), 0);
    juce::MidiBuffer explicitMidi;
    explicitMidi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
    explicitMidi.addEvent (juce::MidiMessage::pitchWheel (1, 8192), 0);
    explicitMidi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
    process (resetMidi, explicitMidi, {});
    float resetToExplicit = maximumBufferDifference (resetBuffer, explicitBuffer);
    float resetToUntouched = maximumBufferDifference (resetBuffer, untouchedBuffer);
    for (int block = 0; block < 200; ++block)
    {
        process ({}, {}, {});
        resetToExplicit = std::max (
            resetToExplicit, maximumBufferDifference (resetBuffer, explicitBuffer));
        resetToUntouched = std::max (
            resetToUntouched, maximumBufferDifference (resetBuffer, untouchedBuffer));
    }
    expect (resetToExplicit < 1.0e-6f,
            "Reset All Controllers does not match an explicit hold lift and wheel return");
    expect (resetToUntouched > 1.0e-3f,
            "Reset All Controllers had no audible effect");
    expect (reset.getActiveVoiceCount() == 1,
            "Reset All Controllers did not lift the hold pedal");
    expect (explicitReturn.getActiveVoiceCount() == 1,
            "the explicit hold lift did not release the pedalled key");
    expect (untouched.getActiveVoiceCount() == 2,
            "the untouched reference lost its pedalled key");

    for (auto* processor : { &reset, &explicitReturn, &untouched })
        processor->releaseResources();
}

void testUiPerformanceLeverMatchesMidiAndCoalesces()
{
    YouKnowAudioProcessor uiDriven;
    YouKnowAudioProcessor midiDriven;
    YouKnowAudioProcessor neutral;
    for (auto* processor : { &uiDriven, &midiDriven, &neutral })
    {
        // Qualify the immediate Direct mailbox/axis adapter. Original's
        // physical lever and received DIN frames have distinct latencies.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        setParameterValue (*processor, parameters::chorusI, 0.0f);
        setParameterValue (*processor, parameters::chorusII, 0.0f);
        setParameterValue (*processor, parameters::benderDco, 0.8f);
        setParameterValue (*processor, parameters::benderVcf, 0.65f);
        setParameterValue (*processor, parameters::benderLfo, 1.0f);
        setParameterValue (*processor, parameters::cutoff, 0.36f);
        setParameterValue (*processor, parameters::dcoLfo, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    setParameterValue (uiDriven, parameters::pitchBend, 1.0f);
    setParameterValue (uiDriven, parameters::modulation, 1.0f);
    juce::AudioBuffer<float> uiBuffer (2, blockSize);
    juce::AudioBuffer<float> midiBuffer (2, blockSize);
    juce::AudioBuffer<float> neutralBuffer (2, blockSize);
    float uiToMidiDifference = 0.0f;
    float drivenToNeutralDifference = 0.0f;

    for (int block = 0; block < 24; ++block)
    {
        juce::MidiBuffer uiMidi, midi, neutralMidi;
        if (block == 0)
        {
            midi.addEvent (juce::MidiMessage::pitchWheel (1, 16383), 0);
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);
            for (auto* events : { &uiMidi, &midi, &neutralMidi })
                events->addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
        }

        uiBuffer.clear();
        midiBuffer.clear();
        neutralBuffer.clear();
        uiDriven.processBlock (uiBuffer, uiMidi);
        midiDriven.processBlock (midiBuffer, midi);
        neutral.processBlock (neutralBuffer, neutralMidi);
        uiToMidiDifference = std::max (
            uiToMidiDifference, maximumBufferDifference (uiBuffer, midiBuffer));
        drivenToNeutralDifference = std::max (
            drivenToNeutralDifference,
            maximumBufferDifference (uiBuffer, neutralBuffer));
    }

    expect (uiToMidiDifference < 1.0e-6f,
            "the UI pitch/mod lever does not match Pitch Wheel plus CC1");
    expect (drivenToNeutralDifference > 1.0e-3f,
            "the UI pitch/mod lever had no audible effect");

    // Thousands of mouse moves may arrive between two audio blocks. The
    // mailbox must coalesce them and retain the final exact spring return.
    for (int index = 0; index < 10000; ++index)
    {
        const float phase = static_cast<float> (index % 201) / 100.0f - 1.0f;
        setParameterValue (uiDriven, parameters::pitchBend, phase);
        setParameterValue (uiDriven, parameters::modulation,
                           static_cast<float> (index % 128) / 127.0f);
    }
    setParameterValue (uiDriven, parameters::pitchBend, 0.0f);
    setParameterValue (uiDriven, parameters::modulation, 0.0f);

    float returnDifference = 0.0f;
    for (int block = 0; block < 16; ++block)
    {
        juce::MidiBuffer uiMidi, midi;
        if (block == 0)
        {
            midi.addEvent (juce::MidiMessage::pitchWheel (1, 8192), 0);
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
        }
        uiBuffer.clear();
        midiBuffer.clear();
        uiDriven.processBlock (uiBuffer, uiMidi);
        midiDriven.processBlock (midiBuffer, midi);
        returnDifference = std::max (
            returnDifference, maximumBufferDifference (uiBuffer, midiBuffer));
    }
    expect (returnDifference < 1.0e-6f,
            "dense UI lever traffic lost the final spring return or reasserted later");

    // Each automation lane only publishes when it changes. Modulation must
    // not overwrite a held external pitch wheel, nor may an old automation
    // value reassert itself on blocks after the host stops changing it.
    float independentAxisDifference = 0.0f;
    for (int block = 0; block < 16; ++block)
    {
        juce::MidiBuffer uiMidi, midi;
        if (block == 0)
            for (auto* events : { &uiMidi, &midi })
            {
                events->addEvent (juce::MidiMessage::pitchWheel (1, 4096), 0);
                events->addEvent (juce::MidiMessage::controllerEvent (1, 1, 77), 0);
            }
        if (block == 2)
        {
            setParameterValue (uiDriven, parameters::modulation, 0.5f);
            midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, 64), 0);
        }
        if (block == 4)
            for (auto* events : { &uiMidi, &midi })
                events->addEvent (juce::MidiMessage::controllerEvent (1, 1, 12), 0);
        if (block == 6)
        {
            setParameterValue (uiDriven, parameters::pitchBend, -1.0f);
            midi.addEvent (juce::MidiMessage::pitchWheel (1, 0), 0);
        }
        if (block == 8)
            for (auto* events : { &uiMidi, &midi })
                events->addEvent (juce::MidiMessage::pitchWheel (1, 12000), 0);
        uiBuffer.clear();
        midiBuffer.clear();
        uiDriven.processBlock (uiBuffer, uiMidi);
        midiDriven.processBlock (midiBuffer, midi);
        independentAxisDifference = std::max (
            independentAxisDifference,
            maximumBufferDifference (uiBuffer, midiBuffer));
    }
    expect (independentAxisDifference < 1.0e-6f,
            "performance automation overwrote an unchanged MIDI axis or reasserted later");

    uiDriven.releaseResources();
    midiDriven.releaseResources();
    neutral.releaseResources();
}

void testPerformanceAutomationPersistsOnlyInSessionState()
{
    YouKnowAudioProcessor source;
    source.setCurrentProgram (3);
    const auto patchBefore = source.currentPatchAsSysEx (1);
    setParameterValue (source, parameters::pitchBend, -0.72f);
    setParameterValue (source, parameters::modulation, 0.63f);
    const auto patchAfter = source.currentPatchAsSysEx (1);
    expect (patchBefore.getRawDataSize() == patchAfter.getRawDataSize()
                && std::memcmp (patchBefore.getRawData(), patchAfter.getRawData(),
                                static_cast<std::size_t> (patchBefore.getRawDataSize())) == 0
                && ! source.currentProgramIsEdited(),
            "performance automation changed the stored tone or marked it edited");

    juce::MemoryBlock session;
    source.getStateInformation (session);
    YouKnowAudioProcessor restored;
    restored.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
    const auto expectPosition = [&]
    {
        expect (std::abs (parameterValue (restored, parameters::pitchBend) + 0.72f)
                    < 1.0e-6f
                    && std::abs (parameterValue (restored, parameters::modulation) - 0.63f)
                           < 1.0e-6f,
                "session recall, a program or randomisation moved performance automation");
    };
    expectPosition();
    restored.setCurrentProgram (0);
    expectPosition();
    restored.setCurrentProgram (7);
    expectPosition();
    restored.randomizeParameters (1.0f);
    expectPosition();
}

void testPerformanceLeverSpringsAndEditorCloseNeutralisesIt()
{
    YouKnowPerformanceLever lever;
    lever.setSize (120, 122);
    float callbackBend = 0.0f;
    float callbackMod = 0.0f;
    int callbackCount = 0;
    lever.onPositionChanged = [&] (float bend, float modulation)
    {
        callbackBend = bend;
        callbackMod = modulation;
        ++callbackCount;
    };

    expect (lever.getWantsKeyboardFocus() && lever.hasFocusOutline(),
            "the performance lever is not reachable or visible to keyboard users");
    auto accessibility = lever.createAccessibilityHandler();
    auto* accessibleValue = accessibility->getValueInterface();
    expect (accessibility->getRole() == juce::AccessibilityRole::group
                && accessibleValue != nullptr && accessibleValue->isReadOnly(),
            "the two-axis lever has no truthful read-only accessibility value");

    expect (lever.keyPressed (juce::KeyPress { juce::KeyPress::rightKey })
                && lever.keyPressed (juce::KeyPress { juce::KeyPress::upKey })
                && lever.getPitchBend() == 1.0f
                && lever.getModulation() == 1.0f,
            "arrow keys do not reach the performance lever's full axes");
    if (accessibleValue != nullptr)
        expect (accessibleValue->getCurrentValueAsString()
                    == "Pitch bend +100%, modulation 100%",
                "the performance lever's accessible value does not name both axes");
    expect (lever.keyStateChanged (false)
                && lever.getPitchBend() == 0.0f
                && lever.getModulation() == 0.0f,
            "the keyboard-operated performance lever did not spring to zero");
    expect (! lever.keyPressed (juce::KeyPress { 'A' }),
            "the performance lever consumed an unrelated key");

    lever.mouseDown (mouseEventFor (
        lever, { 112.0f, 28.0f },
        juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
    expect (lever.getPitchBend() > 0.9f && lever.getModulation() > 0.9f,
            "the vector lever does not reach positive bend and full modulation");
    lever.mouseUp (mouseEventFor (lever, { 112.0f, 28.0f }, {}));
    expect (lever.getPitchBend() == 0.0f && lever.getModulation() == 0.0f
                && callbackBend == 0.0f && callbackMod == 0.0f
                && callbackCount >= 2,
            "the vector lever did not publish its exact spring return");

    lever.mouseDown (mouseEventFor (
        lever, { 8.0f, 110.0f },
        juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
    expect (lever.getPitchBend() < -0.9f && lever.getModulation() == 0.0f,
            "the vector lever does not reach negative bend or clamp downward mod");
    lever.mouseUp (mouseEventFor (lever, { 8.0f, 110.0f }, {}));

    // The editor owns the live gesture. Closing it while the mouse is held is
    // equivalent to letting go and must supersede the displaced mailbox value.
    YouKnowAudioProcessor closedEditor;
    YouKnowAudioProcessor reference;
    for (auto* processor : { &closedEditor, &reference })
    {
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        setParameterValue (*processor, parameters::benderDco, 1.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor (closedEditor.createEditor());
    auto* editorLever = editor != nullptr
        ? dynamic_cast<YouKnowPerformanceLever*> (
              findDescendantNamed (*editor, "Pitch and modulation lever"))
        : nullptr;
    expect (editorLever != nullptr, "the editor has no performance lever to close");
    if (editorLever != nullptr)
    {
        const auto upperRight = juce::Point<float> {
            static_cast<float> (editorLever->getWidth() - 2), 2.0f };
        editorLever->mouseDown (mouseEventFor (
            *editorLever, upperRight,
            juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
    }
    editor.reset();

    juce::AudioBuffer<float> closedBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    float difference = 0.0f;
    for (int block = 0; block < 12; ++block)
    {
        juce::MidiBuffer closedMidi, referenceMidi;
        if (block == 0)
        {
            closedMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
            referenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
        }
        closedBuffer.clear();
        referenceBuffer.clear();
        closedEditor.processBlock (closedBuffer, closedMidi);
        reference.processBlock (referenceBuffer, referenceMidi);
        difference = std::max (
            difference, maximumBufferDifference (closedBuffer, referenceBuffer));
    }
    expect (difference < 1.0e-6f,
            "closing the editor during a lever drag left pitch/mod latched");

    closedEditor.releaseResources();
    reference.releaseResources();

    // An untouched on-screen lever owns no controller state. Opening and
    // closing the editor must therefore leave an external controller's held
    // Pitch Wheel and CC1 positions alone; hosts are not required to resend
    // either value when a plug-in window disappears.
    YouKnowAudioProcessor externalWithEditor;
    YouKnowAudioProcessor externalReference;
    for (auto* processor : { &externalWithEditor, &externalReference })
    {
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        setParameterValue (*processor, parameters::chorusI, 0.0f);
        setParameterValue (*processor, parameters::chorusII, 0.0f);
        setParameterValue (*processor, parameters::benderDco, 0.8f);
        setParameterValue (*processor, parameters::benderLfo, 0.7f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> externalEditorBuffer (2, blockSize);
    juce::AudioBuffer<float> externalReferenceBuffer (2, blockSize);
    for (int block = 0; block < 8; ++block)
    {
        juce::MidiBuffer editorMidi, referenceMidi;
        if (block == 0)
        {
            for (auto* events : { &editorMidi, &referenceMidi })
            {
                events->addEvent (juce::MidiMessage::pitchWheel (1, 15100), 0);
                events->addEvent (juce::MidiMessage::controllerEvent (1, 1, 103), 0);
                events->addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
            }
        }
        externalEditorBuffer.clear();
        externalReferenceBuffer.clear();
        externalWithEditor.processBlock (externalEditorBuffer, editorMidi);
        externalReference.processBlock (externalReferenceBuffer, referenceMidi);
    }

    {
        std::unique_ptr<juce::AudioProcessorEditor> untouchedEditor (
            externalWithEditor.createEditor());
        expect (untouchedEditor != nullptr,
                "the processor produced no editor for the external-controller check");
    }

    float externalDifference = 0.0f;
    for (int block = 0; block < 16; ++block)
    {
        juce::MidiBuffer editorMidi, referenceMidi;
        externalEditorBuffer.clear();
        externalReferenceBuffer.clear();
        externalWithEditor.processBlock (externalEditorBuffer, editorMidi);
        externalReference.processBlock (externalReferenceBuffer, referenceMidi);
        externalDifference = std::max (
            externalDifference,
            maximumBufferDifference (externalEditorBuffer,
                                     externalReferenceBuffer));
    }
    expect (externalDifference < 1.0e-6f,
            "closing an untouched editor cleared external pitch/mod state");

    externalWithEditor.releaseResources();
    externalReference.releaseResources();
}

void testPerformanceLeverAutomationGesturesAndHostFeedback()
{
    YouKnowAudioProcessor processor;
    auto* bend = processor.parameters.getParameter (parameters::pitchBend);
    auto* modulation = processor.parameters.getParameter (parameters::modulation);
    expect (bend != nullptr && modulation != nullptr,
            "the performance axes have no host parameters");
    if (bend == nullptr || modulation == nullptr)
        return;
    AutomationRecorder bendRecorder (*bend), modRecorder (*modulation);
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    auto* lever = editor != nullptr
        ? dynamic_cast<YouKnowPerformanceLever*> (
              findDescendantNamed (*editor, "Pitch and modulation lever"))
        : nullptr;
    expect (lever != nullptr, "the host automation check has no performance lever");
    if (lever == nullptr)
        return;
    expect (bendRecorder.events.empty() && modRecorder.events.empty(),
            "creating the lever wrote parameters or began a host gesture");

    setParameterValue (processor, parameters::pitchBend, -0.75f);
    setParameterValue (processor, parameters::modulation, 0.625f);
    expect (std::abs (lever->getPitchBend() + 0.75f) < 1.0e-6f
                && std::abs (lever->getModulation() - 0.625f) < 1.0e-6f,
            "the visible performance lever did not follow host automation");
    expect (bendRecorder.events == std::vector<char> { 'v' }
                && modRecorder.events == std::vector<char> { 'v' },
            "host automation fed back additional values or UI gestures");

    bendRecorder.clear();
    modRecorder.clear();
    editor.reset();
    expect (bendRecorder.events.empty() && modRecorder.events.empty()
                && std::abs (parameterValue (processor, parameters::pitchBend) + 0.75f)
                       < 1.0e-6f
                && std::abs (parameterValue (processor, parameters::modulation) - 0.625f)
                       < 1.0e-6f,
            "closing an untouched lever reset host automation or emitted a gesture");

    editor.reset (processor.createEditor());
    lever = editor != nullptr
        ? dynamic_cast<YouKnowPerformanceLever*> (
              findDescendantNamed (*editor, "Pitch and modulation lever"))
        : nullptr;
    expect (lever != nullptr, "the reopened editor has no performance lever");
    if (lever == nullptr)
        return;
    expect (std::abs (lever->getPitchBend() + 0.75f) < 1.0e-6f
                && std::abs (lever->getModulation() - 0.625f) < 1.0e-6f
                && bendRecorder.events.empty() && modRecorder.events.empty(),
            "reopening the editor did not quietly restore the automated lever position");

    const auto expectCompleteGesture = [&] (const char* action)
    {
        for (auto* recorder : { &bendRecorder, &modRecorder })
        {
            expect (recorder->events.size() >= 3
                        && recorder->events.front() == 'b'
                        && recorder->events.back() == 'e'
                        && std::count (recorder->events.begin(), recorder->events.end(), 'b') == 1
                        && std::count (recorder->events.begin(), recorder->events.end(), 'e') == 1
                        && ! recorder->values.empty()
                        && std::abs (recorder->values.back()) < 1.0e-6f,
                    std::string (action)
                        + " did not record one balanced host gesture ending with spring return");
            recorder->clear();
        }
    };
    const auto upperRight = juce::Point<float> {
        static_cast<float> (lever->getWidth() - 2), 2.0f };
    const auto held = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    lever->mouseDown (mouseEventFor (*lever, upperRight, held));
    lever->mouseDrag (mouseEventFor (*lever, { 2.0f, 2.0f }, held));
    lever->mouseUp (mouseEventFor (*lever, { 2.0f, 2.0f }, {}));
    expectCompleteGesture ("Mouse drag");

    lever->keyPressed (juce::KeyPress { juce::KeyPress::rightKey });
    lever->keyPressed (juce::KeyPress { juce::KeyPress::upKey });
    lever->keyStateChanged (false);
    expectCompleteGesture ("Arrow keys");

    lever->mouseDown (mouseEventFor (*lever, upperRight, held));
    lever->focusLost (juce::Component::focusChangedDirectly);
    expectCompleteGesture ("Losing focus during a drag");
    lever->mouseDrag (mouseEventFor (*lever, upperRight, held));
    lever->mouseUp (mouseEventFor (*lever, upperRight, {}));
    expect (bendRecorder.events.empty() && modRecorder.events.empty()
                && std::abs (parameterValue (processor, parameters::pitchBend)) < 1.0e-6f
                && std::abs (parameterValue (processor, parameters::modulation)) < 1.0e-6f,
            "a stray pointer event after focus loss reopened the ended gesture");

    lever->mouseDown (mouseEventFor (*lever, upperRight, held));
    editor.reset();
    expectCompleteGesture ("Closing during a drag");
    expect (std::abs (parameterValue (processor, parameters::pitchBend)) < 1.0e-6f
                && std::abs (parameterValue (processor, parameters::modulation)) < 1.0e-6f,
            "closing an active lever left its host automation lanes displaced");
}

void testPanicSilencesEverything()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    for (int note = 60; note < 66; ++note)
        midi.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 8);
    expect (processor.getActiveVoiceCount() > 0, "no voices to silence");

    processor.requestPanic();
    renderBlocks (processor, buffer, 4);
    expect (processor.getActiveVoiceCount() == 0, "panic left voices sounding");

    processor.releaseResources();
}

void testStateRoundTripAndMigration()
{
    YouKnowAudioProcessor source;
    setParameterValue (source, parameters::volume, 0.50f);
    setParameterValue (source, parameters::cutoff, 0.31f);
    setParameterValue (source, parameters::resonance, 0.77f);
    setParameterValue (source, parameters::chorusII, 1.0f);
    setParameterValue (source, parameters::range, 0.0f);
    setParameterValue (source, parameters::calibration, 0.17f);
    setParameterValue (source, parameters::vcfTanhMode, 1.0f);
    setParameterValue (source, parameters::vcfFastEarlyMode, 1.0f);
    setParameterValue (source, parameters::quality, 2.0f);
    setParameterValue (source, parameters::aging, 0.0f);

    const auto removeParameter = [] (juce::ValueTree& state, const char* id)
    {
        for (int index = state.getNumChildren(); --index >= 0;)
            if (state.getChild (index).getProperty ("id").toString()
                    == id)
                state.removeChild (index, nullptr);
    };

    const auto serialise = [] (const juce::ValueTree& state,
                               juce::MemoryBlock& destination)
    {
        if (const auto xml = state.createXml())
        {
            juce::AudioProcessor::copyXmlToBinary (*xml, destination);
            return true;
        }
        return false;
    };

    juce::MemoryBlock state;
    source.getStateInformation (state);

    YouKnowAudioProcessor destination;
    destination.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    expect (std::abs (parameterValue (destination, parameters::cutoff) - 0.31f) < 1.0e-4f,
            "cutoff did not survive a state round trip");
    expect (std::abs (parameterValue (destination, parameters::resonance) - 0.77f) < 1.0e-4f,
            "resonance did not survive a state round trip");
    expect (std::abs (parameterValue (destination, parameters::chorusII) - 1.0f) < 1.0e-4f,
            "the effect switch did not survive a state round trip");
    expect (std::abs (parameterValue (destination, parameters::calibration) - 0.17f)
                < 1.0e-4f,
            "an explicit Unit Character value did not survive a state round trip");
    expect (std::abs (parameterValue (destination, parameters::volume) - 0.50f)
                < 1.0e-4f,
            "a current loaded-law Volume value was incorrectly migrated");
    expect (std::abs (parameterValue (destination, parameters::vcfTanhMode) - 1.0f)
                < 1.0e-4f,
            "the VCF tanh choice did not survive a state round trip");
    expect (std::abs (parameterValue (
                         destination, parameters::vcfFastEarlyMode) - 1.0f)
                < 1.0e-4f,
            "the VCF Fast Early choice did not survive a state round trip");
    expect (juce::roundToInt (parameterValue (destination, parameters::quality)) == 2
                && parameterValue (destination, parameters::aging) == 0.0f,
            "new-instance defaults replaced explicit saved Quality or Aging");

    auto preQualityAndAging = source.parameters.copyState();
    removeParameter (preQualityAndAging, parameters::quality);
    removeParameter (preQualityAndAging, parameters::legacyHq);
    removeParameter (preQualityAndAging, parameters::aging);
    juce::MemoryBlock historicalSettings;
    if (serialise (preQualityAndAging, historicalSettings))
    {
        YouKnowAudioProcessor migrated;
        migrated.setStateInformation (historicalSettings.getData(),
                                      static_cast<int> (historicalSettings.getSize()));
        expect (juce::roundToInt (parameterValue (migrated, parameters::quality)) == 2
                    && parameterValue (migrated, parameters::aging) == 0.0f,
                "new-instance defaults changed missing historical Quality or Aging");
    }
    else
    {
        expect (false, "could not serialise historical Quality/Aging settings");
    }

    // A host may write any normalised float even to a switch. Keep the public
    // parameter value on a legal endpoint so saving and restoring an unchanged
    // logical switch cannot leave a stale fractional controller value behind.
    if (auto* pulse = destination.parameters.getParameter (parameters::pulse))
    {
        pulse->setValue (0.413568f);
        expect (pulse->getValue() == 0.0f,
                "a fractional host write was retained by a boolean parameter");
    }
    else
    {
        expect (false, "the Pulse parameter was missing");
    }

    // A schema-less state with an explicit historical Calibration value must
    // retain it. The schema migration is about choosing a fallback for a missing
    // child, never about replacing sound that the session actually stored.
    const auto legacyExplicit = source.parameters.copyState();
    juce::MemoryBlock legacyExplicitBytes;
    if (serialise (legacyExplicit, legacyExplicitBytes))
    {
        YouKnowAudioProcessor migrated;
        migrated.setStateInformation (legacyExplicitBytes.getData(),
                                      static_cast<int> (legacyExplicitBytes.getSize()));
        expect (std::abs (parameterValue (migrated, parameters::calibration) - 0.17f)
                    < 1.0e-4f,
                "a schema-less explicit Calibration value was overwritten");
    }
    else
    {
        expect (false, "could not serialise a schema-less explicit state");
    }

    // A schema-less state written before Calibration existed keeps the legacy
    // 35% sound. This is deliberately not the new parameter's default.
    auto trimmed = legacyExplicit.createCopy();
    removeParameter (trimmed, parameters::calibration);

    juce::MemoryBlock legacy;
    if (serialise (trimmed, legacy))
    {
        YouKnowAudioProcessor migrated;
        migrated.setStateInformation (legacy.getData(),
                                      static_cast<int> (legacy.getSize()));
        expect (std::abs (parameterValue (migrated, parameters::calibration) - 0.35f)
                    < 1.0e-4f,
                "a legacy missing Calibration did not receive the historical 35%");
        expect (std::abs (parameterValue (migrated, parameters::cutoff) - 0.31f) < 1.0e-4f,
                "loading an older state discarded the parameters it did carry");
    }
    else
    {
        expect (false, "could not serialise a trimmed state");
    }

    // Current saves carry an explicit root schema. If a current-schema state is
    // partial or hand-edited and omits Unit Character, normal default filling
    // must use today's layout default rather than the legacy 35% fallback.
    const auto savedXml = juce::AudioProcessor::getXmlFromBinary (
        state.getData(), static_cast<int> (state.getSize()));
    expect (savedXml != nullptr, "could not decode a current saved state");
    if (savedXml != nullptr)
    {
        auto currentMissing = juce::ValueTree::fromXml (*savedXml);
        expect (static_cast<int> (currentMissing.getProperty (
                    "stateSchemaVersion", 0)) == 5,
                "a current saved state has no Unit Character schema marker");

        // Schema 1 used a squared Volume law after the old unloaded coupling
        // boundary. A saved 50% value must move to the new loaded-linear shaft
        // position that preserves that former static attenuation as closely as
        // the real full-travel load permits.
        auto legacyVolume = currentMissing.createCopy();
        legacyVolume.setProperty ("stateSchemaVersion", 1, nullptr);
        juce::MemoryBlock legacyVolumeBytes;
        if (serialise (legacyVolume, legacyVolumeBytes))
        {
            YouKnowAudioProcessor migrated;
            migrated.setStateInformation (
                legacyVolumeBytes.getData(),
                static_cast<int> (legacyVolumeBytes.getSize()));
            const float restored = parameterValue (migrated, parameters::volume);
            const float formerGain =
                YouKnowEngine::outputCouplingHighGain() * 0.25f;
            expect (std::abs (
                        YouKnowEngine::outputCouplingHighGain (restored)
                        - formerGain) < 2.0e-5f,
                    "schema-1 Volume did not preserve its former static gain");
            expect (restored < 0.5f,
                    "schema-1 squared Volume was mistaken for a linear shaft value");
        }
        else
        {
            expect (false, "could not serialise a schema-1 Volume state");
        }

        // Schema 3 predates the selectable VCF kernel. Even if the receiving
        // instance currently uses Fast, a missing choice must restore Exact so
        // an old session cannot silently change sound.
        auto preTanhChoice = currentMissing.createCopy();
        preTanhChoice.setProperty ("stateSchemaVersion", 3, nullptr);
        removeParameter (preTanhChoice, parameters::vcfTanhMode);
        removeParameter (preTanhChoice, parameters::vcfFastEarlyMode);
        juce::MemoryBlock preTanhBytes;
        if (serialise (preTanhChoice, preTanhBytes))
        {
            YouKnowAudioProcessor migrated;
            setParameterValue (migrated, parameters::vcfTanhMode, 1.0f);
            setParameterValue (migrated, parameters::vcfFastEarlyMode, 1.0f);
            migrated.setStateInformation (
                preTanhBytes.getData(), static_cast<int> (preTanhBytes.getSize()));
            expect (std::abs (parameterValue (migrated, parameters::vcfTanhMode))
                        < 1.0e-4f,
                    "a pre-VCF-tanh state did not restore the Exact default");
            expect (std::abs (parameterValue (
                                 migrated, parameters::vcfFastEarlyMode))
                        < 1.0e-4f,
                    "a pre-VCF-tanh state did not restore the Hermite Early default");
        }
        else
        {
            expect (false, "could not serialise a pre-VCF-tanh state");
        }

        // Schema 4 carried the two-choice VCF Tanh selector but predates the
        // separate Fast-Early kernel. Restoring it must retain Fast while
        // replacing any stale live Cubic choice with the Hermite default.
        auto preFastEarlyChoice = currentMissing.createCopy();
        preFastEarlyChoice.setProperty ("stateSchemaVersion", 4, nullptr);
        removeParameter (preFastEarlyChoice, parameters::vcfFastEarlyMode);
        juce::MemoryBlock preFastEarlyBytes;
        if (serialise (preFastEarlyChoice, preFastEarlyBytes))
        {
            YouKnowAudioProcessor migrated;
            setParameterValue (migrated, parameters::vcfFastEarlyMode, 1.0f);
            migrated.setStateInformation (
                preFastEarlyBytes.getData(),
                static_cast<int> (preFastEarlyBytes.getSize()));
            expect (std::abs (parameterValue (
                                 migrated, parameters::vcfFastEarlyMode))
                        < 1.0e-4f,
                    "a pre-VCF-Fast-Early state did not restore Hermite");
            expect (std::abs (parameterValue (
                                 migrated, parameters::vcfTanhMode) - 1.0f)
                        < 1.0e-4f,
                    "VCF Fast changed while adding its Early default");
        }
        else
        {
            expect (false, "could not serialise a pre-VCF-Fast-Early state");
        }

        removeParameter (currentMissing, parameters::calibration);

        juce::MemoryBlock currentMissingBytes;
        if (serialise (currentMissing, currentMissingBytes))
        {
            YouKnowAudioProcessor migrated;
            migrated.setStateInformation (
                currentMissingBytes.getData(),
                static_cast<int> (currentMissingBytes.getSize()));
            expect (std::abs (parameterValue (migrated, parameters::calibration)
                              - 1.0f) < 1.0e-4f,
                    "a current missing Unit Character did not receive the "
                    "layout default");
        }
        else
        {
            expect (false, "could not serialise a current partial state");
        }
    }
}

void testMalformedStateCannotReplaceAWorkingPreset()
{
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (9);
    setParameterValue (processor, parameters::cutoff, 0.31415f);
    setParameterValue (processor, parameters::volume, 0.4321f);
    juce::MemoryBlock before;
    processor.getStateInformation (before);
    const auto originalXml = juce::AudioProcessor::getXmlFromBinary (
        before.getData(), static_cast<int> (before.getSize()));
    expect (originalXml != nullptr, "cannot build malformed-state fixtures");
    if (originalXml == nullptr)
        return;
    const auto original = juce::ValueTree::fromXml (*originalXml);
    const auto expectUnchanged = [&] (const std::string& context) {
        juce::MemoryBlock after;
        processor.getStateInformation (after);
        expect (before == after && processor.getCurrentProgram() == 9,
                context + " replaced some or all of the working preset");
    };
    const auto loadTree = [&] (const juce::ValueTree& state) {
        juce::MemoryBlock bytes;
        if (const auto xml = state.createXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, bytes);
        expect (! bytes.isEmpty(), "cannot serialise malformed-state fixture");
        processor.setStateInformation (bytes.getData(), static_cast<int> (bytes.getSize()));
    };

    // Exercise every public parameter, including bool/int ranges that would
    // otherwise perform a float-to-integer conversion before the next block.
    for (int index = 0; index < original.getNumChildren(); ++index)
        for (const char* invalid : { "nan", "NaN", "inf", "-inf", "1e100", "-1e100" })
        {
            auto corrupt = original.createCopy();
            corrupt.setProperty ("program", 3, nullptr);
            auto parameter = corrupt.getChild (index);
            parameter.setProperty ("value", invalid, nullptr);
            loadTree (corrupt);
            expectUnchanged (parameter.getProperty ("id").toString().toStdString()
                             + "=" + invalid);
        }

    processor.setStateInformation (nullptr, 128);
    expectUnchanged ("null state buffer");
    processor.setStateInformation (before.getData(), -1);
    expectUnchanged ("negative state length");
    for (int length = 0; length <= 8; ++length)
    {
        processor.setStateInformation (before.getData(), length);
        expectUnchanged ("truncated state header");
    }
    loadTree (juce::ValueTree { "FOREIGN_STATE" });
    expectUnchanged ("foreign state root");

    // Extreme but finite values retain JUCE's established range-clamping
    // contract. Clamping the legacy choices must happen before roundToInt;
    // ±1e30 are valid floats but cannot be converted to an int as-is.
    for (const float extreme : { -1.0e30f, 1.0e30f })
    {
        auto state = original.createCopy();
        state.setProperty ("program", 3, nullptr);
        for (auto child : state)
            child.setProperty ("value", extreme, nullptr);
        loadTree (state);
        expect (processor.getCurrentProgram() == 3,
                "a finite out-of-range state was rejected");
        for (auto* parameter : processor.getParameters())
        {
            const auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter);
            expect (ranged != nullptr, "cannot inspect restored parameter range");
            if (ranged == nullptr)
                continue;
            const auto value = parameterValue (processor, ranged->paramID.toRawUTF8());
            const auto& range = ranged->getNormalisableRange();
            expect (std::isfinite (value) && value >= range.start && value <= range.end,
                    ranged->paramID.toStdString()
                        + " was not finite and in range after an extreme restore");
        }
        expect (parameterValue (processor, parameters::legacyKeyMode)
                    == (extreme > 0.0f ? 2.0f : 0.0f)
                    && parameterValue (processor, parameters::legacyChorus)
                    == (extreme > 0.0f ? 2.0f : 0.0f),
                "finite legacy choices did not clamp to their legal endpoint");

        auto legacy = original.createCopy();
        legacy.removeProperty ("stateSchemaVersion", nullptr);
        for (int index = legacy.getNumChildren(); --index >= 0;)
        {
            auto child = legacy.getChild (index);
            const auto id = child.getProperty ("id").toString();
            if (id == parameters::poly1 || id == parameters::poly2
                || id == parameters::chorusI || id == parameters::chorusII)
                legacy.removeChild (index, nullptr);
            else if (id == parameters::legacyKeyMode || id == parameters::legacyChorus)
                child.setProperty ("value", extreme, nullptr);
        }
        loadTree (legacy);
        expect (parameterValue (processor, parameters::poly1) == 1.0f
                    && parameterValue (processor, parameters::poly2)
                           == (extreme > 0.0f ? 1.0f : 0.0f)
                    && parameterValue (processor, parameters::chorusI) == 0.0f
                    && parameterValue (processor, parameters::chorusII)
                           == (extreme > 0.0f ? 1.0f : 0.0f),
                "extreme finite legacy migration did not preserve endpoint mode");
    }
}

void testLegacySplitModeMigration()
{
    const auto setStored = [] (juce::ValueTree& state, const char* id, float value)
    {
        for (int index = 0; index < state.getNumChildren(); ++index)
        {
            auto child = state.getChild (index);
            if (child.getProperty ("id").toString() == id)
            {
                child.setProperty ("value", value, nullptr);
                return;
            }
        }
        expect (false, std::string ("legacy fixture is missing ") + id);
    };
    const auto removeStored = [] (juce::ValueTree& state, const char* id)
    {
        for (int index = state.getNumChildren(); --index >= 0;)
            if (state.getChild (index).getProperty ("id").toString() == id)
                state.removeChild (index, nullptr);
    };

    YouKnowAudioProcessor source;
    for (int key = 0; key < 3; ++key)
        for (int chorus = 0; chorus < 3; ++chorus)
        {
            auto legacyState = source.parameters.copyState();
            removeStored (legacyState, parameters::poly1);
            removeStored (legacyState, parameters::poly2);
            removeStored (legacyState, parameters::chorusI);
            removeStored (legacyState, parameters::chorusII);
            setStored (legacyState, parameters::legacyKeyMode,
                       static_cast<float> (key));
            setStored (legacyState, parameters::legacyChorus,
                       static_cast<float> (chorus));

            juce::MemoryBlock bytes;
            if (const auto xml = legacyState.createXml())
                juce::AudioProcessor::copyXmlToBinary (*xml, bytes);
            else
            {
                expect (false, "could not serialise a genuine legacy mode state");
                continue;
            }

            YouKnowAudioProcessor restored;
            restored.setStateInformation (bytes.getData(),
                                          static_cast<int> (bytes.getSize()));
            const auto expectedKey = static_cast<KeyMode> (key);
            const auto expectedChorus = static_cast<ChorusMode> (chorus);
            expect ((parameterValue (restored, parameters::poly1) > 0.5f)
                        == poly1Engaged (expectedKey),
                    "legacy key mode restored the wrong Poly 1 lamp");
            expect ((parameterValue (restored, parameters::poly2) > 0.5f)
                        == poly2Engaged (expectedKey),
                    "legacy key mode restored the wrong Poly 2 lamp");
            expect ((parameterValue (restored, parameters::chorusI) > 0.5f)
                        == chorusOneEngaged (expectedChorus),
                    "legacy chorus restored the wrong Chorus I lamp");
            expect ((parameterValue (restored, parameters::chorusII) > 0.5f)
                        == chorusTwoEngaged (expectedChorus),
                    "legacy chorus restored the wrong Chorus II lamp");
        }

    // Sessions written before the quality ladder carry the two-state `hq`
    // boolean. It names the ladder's two endpoints and nothing between them, so
    // on restores as the deepest rung and off as the cheapest -- and a state
    // that already carries the ladder keeps it whatever the obsolete entry says.
    const auto restoreWithLegacyHq = [&] (float legacyValue, bool keepLadder,
                                          int ladderChoice)
    {
        auto legacy = source.parameters.copyState();
        if (keepLadder)
            setStored (legacy, parameters::quality,
                       static_cast<float> (ladderChoice));
        else
            removeStored (legacy, parameters::quality);
        setStored (legacy, parameters::legacyHq, legacyValue);

        juce::MemoryBlock bytes;
        if (const auto xml = legacy.createXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, bytes);
        else
        {
            expect (false, "could not serialise a legacy HQ state");
            return -1;
        }
        YouKnowAudioProcessor restored;
        restored.setStateInformation (bytes.getData(),
                                      static_cast<int> (bytes.getSize()));
        return juce::roundToInt (parameterValue (restored, parameters::quality));
    };
    expect (restoreWithLegacyHq (1.0f, false, 0)
                == YouKnowAudioProcessor::qualityChoiceCount - 1,
            "a session saved with HQ on did not restore the deepest rung");
    expect (restoreWithLegacyHq (0.0f, false, 0) == 0,
            "a session saved with HQ off did not restore the cheapest rung");
    expect (restoreWithLegacyHq (0.0f, true, 1) == 1,
            "an obsolete HQ entry overruled a state that already carries the "
            "quality ladder");

    // A short-lived pair-based state could store neither POLY lamp even though
    // the firmware cannot. Saving and restoring it must expose the same Poly 1
    // fallback the audio engine uses.
    setParameterValue (source, parameters::poly1, 0.0f);
    setParameterValue (source, parameters::poly2, 0.0f);
    juce::MemoryBlock invalidPair;
    source.getStateInformation (invalidPair);
    YouKnowAudioProcessor canonical;
    canonical.setStateInformation (invalidPair.getData(),
                                   static_cast<int> (invalidPair.getSize()));
    expect (parameterValue (canonical, parameters::poly1) > 0.5f
                && parameterValue (canonical, parameters::poly2) < 0.5f,
            "a both-off POLY state did not canonicalise to Poly 1");

    // A partially written pair must be reconstructed from the member that did
    // survive, not from Poly 1's global default. In particular, `poly2=true`
    // plus a missing Poly 1 child still means Poly 2 -- not Unison.
    const auto restorePartialPair = [&] (bool keepPoly1, float survivingValue)
    {
        auto partial = source.parameters.copyState();
        setStored (partial, parameters::poly1, keepPoly1 ? survivingValue : 0.0f);
        setStored (partial, parameters::poly2, keepPoly1 ? 0.0f : survivingValue);
        removeStored (partial, keepPoly1 ? parameters::poly2 : parameters::poly1);

        juce::MemoryBlock bytes;
        if (const auto xml = partial.createXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, bytes);
        else
        {
            expect (false, "could not serialise a partial POLY pair");
            return std::pair { false, false };
        }

        YouKnowAudioProcessor restored;
        restored.setStateInformation (bytes.getData(), static_cast<int> (bytes.getSize()));
        return std::pair {
            parameterValue (restored, parameters::poly1) > 0.5f,
            parameterValue (restored, parameters::poly2) > 0.5f
        };
    };

    expect (restorePartialPair (false, 1.0f) == std::pair { false, true },
            "a poly2-only state restored as something other than Poly 2");
    expect (restorePartialPair (true, 0.0f) == std::pair { false, true },
            "a surviving Poly 1 off lamp did not reconstruct Poly 2");
    expect (restorePartialPair (true, 1.0f) == std::pair { true, false },
            "a poly1-only state restored as something other than Poly 1");
    expect (restorePartialPair (false, 0.0f) == std::pair { true, false },
            "a surviving Poly 2 off lamp did not reconstruct Poly 1");

    // Chorus differs from POLY in one important respect: both lamps off is a
    // legal state. A surviving on lamp is therefore conclusive, while a
    // surviving off lamp can use the legacy choice only when that choice names
    // the missing mode. Exercise both missing-member directions so migration
    // does not accidentally depend on Chorus I being the surviving child.
    const auto restorePartialChorus = [&] (bool keepChorusI,
                                           float survivingValue,
                                           int legacyMode)
    {
        auto partial = source.parameters.copyState();
        setStored (partial, parameters::legacyChorus,
                   static_cast<float> (legacyMode));
        setStored (partial, parameters::chorusI,
                   keepChorusI ? survivingValue : 0.0f);
        setStored (partial, parameters::chorusII,
                   keepChorusI ? 0.0f : survivingValue);
        removeStored (partial, keepChorusI ? parameters::chorusII
                                           : parameters::chorusI);

        juce::MemoryBlock bytes;
        if (const auto xml = partial.createXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, bytes);
        else
        {
            expect (false, "could not serialise a partial chorus pair");
            return std::pair { false, false };
        }

        YouKnowAudioProcessor restored;
        restored.setStateInformation (bytes.getData(),
                                      static_cast<int> (bytes.getSize()));
        return std::pair {
            parameterValue (restored, parameters::chorusI) > 0.5f,
            parameterValue (restored, parameters::chorusII) > 0.5f
        };
    };

    expect (restorePartialChorus (true, 1.0f, 2)
                == std::pair { true, false },
            "a surviving Chorus I on lamp lost to stale legacy Chorus II");
    expect (restorePartialChorus (false, 1.0f, 1)
                == std::pair { false, true },
            "a surviving Chorus II on lamp lost to stale legacy Chorus I");
    expect (restorePartialChorus (true, 0.0f, 2)
                == std::pair { false, true },
            "a missing Chorus II lamp was not recovered from its legacy mode");
    expect (restorePartialChorus (false, 0.0f, 1)
                == std::pair { true, false },
            "a missing Chorus I lamp was not recovered from its legacy mode");
    expect (restorePartialChorus (true, 0.0f, 0)
                == std::pair { false, false },
            "a legal chorus-off state was changed while Chorus II was missing");
    expect (restorePartialChorus (false, 0.0f, 0)
                == std::pair { false, false },
            "a legal chorus-off state was changed while Chorus I was missing");
}

// The PWM slider copies the loaded hardware pot, which stores byte 105 at full
// travel (Docs/decisions.md, 2026-09-22). A patch byte above that reach is
// held at the slider's top instead of pinning the pulse.
void testPwmSliderStopsWhereTheLoadedPotStops()
{
    YouKnowAudioProcessor processor;
    const auto* pwm = processor.parameters.getParameter (parameters::pwm);
    expect (pwm != nullptr, "the PWM parameter is missing");
    if (pwm == nullptr)
        return;
    const float top = YouKnowEngine::pwmPanelTopPosition;
    expect (pwm->getNormalisableRange().end == top,
            "the PWM slider does not end at the loaded pot's reach");
    expect (pwm->getText (1.0f, 16) == "100%",
            "the PWM slider's full travel does not read 100%");

    auto patch = processor.currentPatch();
    patch.pwm = 1.0f;
    processor.applyPatch (patch);
    expect (std::abs (parameterValue (processor, parameters::pwm) - top) < 1.0e-6f,
            "an overrange PWM byte passed the loaded pot's reach");
    std::array<std::uint8_t, sysex::toneByteCount> tone {};
    sysex::toneBytesFromPatch (processor.currentPatch(), tone.data());
    expect (tone[static_cast<std::size_t> (sysex::ToneParameter::DcoPwm)] == 105,
            "the PWM slider's top is not stored as byte 105");
}

void testEveryStoredPatchFieldRecallsWithoutMovingPerformanceControls()
{
    YouKnowAudioProcessor processor;

    // Give every non-patch control a conspicuous value. A recall must leave
    // all of these alone: they describe the current performance or the model,
    // not one of the JUNO's stored tones.
    constexpr auto performanceValues = std::to_array<std::pair<const char*, float>> ({
        { parameters::volume,       0.23f },
        { parameters::outputTrimDb, 9.5f },
        { parameters::benderDco,    0.41f },
        { parameters::benderVcf,    0.37f },
        { parameters::benderLfo,    0.29f },
        { parameters::portamento,   0.31f },
        { parameters::legacyKeyMode, 1.0f },
        { parameters::poly1,        0.0f },
        { parameters::poly2,        1.0f },
        { parameters::legacyChorus, 1.0f },
        { parameters::transpose,   -7.0f },
        { parameters::masterTune,  13.0f },
        { parameters::velocity,     0.43f },
        { parameters::calibration,  0.17f },
        { parameters::aging,        0.19f },
        { parameters::pitchBend,   -0.72f },
        { parameters::modulation,  0.63f },
        { parameters::chorusNoise,  0.27f },
        { parameters::polyphony,    4.0f },
        { parameters::quality,      0.0f },
        { parameters::vcfTanhMode,  1.0f },
        { parameters::vcfFastEarlyMode, 1.0f },
    });
    std::array<float, performanceValues.size()> storedPerformanceValues {};
    for (std::size_t index = 0; index < performanceValues.size(); ++index)
    {
        const auto& [id, value] = performanceValues[index];
        setParameterValue (processor, id, value);
        // Host normalisation can round a wide dB range by several float ULPs.
        // This test checks that recall preserves the actual stored value.
        storedPerformanceValues[index] = parameterValue (processor, id);
    }

    // All sixteen continuous bytes deliberately differ, so swapping or
    // omitting any two fields cannot accidentally pass. The eight stored
    // switch fields likewise exercise the non-default side where possible.
    sysex::Patch expected {};
    expected.lfoRate = 0.03f;
    expected.lfoDelay = 0.09f;
    expected.dcoLfo = 0.15f;
    expected.pwm = 0.21f;
    expected.noise = 0.27f;
    expected.cutoff = 0.33f;
    expected.resonance = 0.39f;
    expected.vcfEnv = 0.45f;
    expected.vcfLfo = 0.51f;
    expected.keyFollow = 0.57f;
    expected.vcaLevel = 0.63f;
    expected.attack = 0.69f;
    expected.decay = 0.75f;
    expected.sustain = 0.81f;
    expected.release = 0.87f;
    expected.sub = 0.93f;
    expected.range = DcoRange::Four;
    expected.saw = false;
    expected.pulse = true;
    expected.pwmSource = PwmSource::Lfo;
    expected.vcaMode = VcaMode::Gate;
    expected.envPolarity = EnvPolarity::Inverted;
    expected.highPass = HighPassMode::Three;
    expected.chorus = ChorusMode::OneTwo;

    processor.applyPatch (expected);
    const auto recalled = processor.currentPatch();
    const auto same = [] (float first, float second)
    {
        return std::abs (first - second) < 1.0e-6f;
    };

    expect (same (recalled.lfoRate, expected.lfoRate), "LFO rate recalled incorrectly");
    expect (same (recalled.lfoDelay, expected.lfoDelay), "LFO delay recalled incorrectly");
    expect (same (recalled.dcoLfo, expected.dcoLfo), "DCO LFO recalled incorrectly");
    expect (same (recalled.pwm, expected.pwm), "PWM recalled incorrectly");
    expect (same (recalled.noise, expected.noise), "noise recalled incorrectly");
    expect (same (recalled.cutoff, expected.cutoff), "cutoff recalled incorrectly");
    expect (same (recalled.resonance, expected.resonance), "resonance recalled incorrectly");
    expect (same (recalled.vcfEnv, expected.vcfEnv), "VCF envelope recalled incorrectly");
    expect (same (recalled.vcfLfo, expected.vcfLfo), "VCF LFO recalled incorrectly");
    expect (same (recalled.keyFollow, expected.keyFollow), "key follow recalled incorrectly");
    expect (same (recalled.vcaLevel, expected.vcaLevel), "VCA level recalled incorrectly");
    expect (same (recalled.attack, expected.attack), "attack recalled incorrectly");
    expect (same (recalled.decay, expected.decay), "decay recalled incorrectly");
    expect (same (recalled.sustain, expected.sustain), "sustain recalled incorrectly");
    expect (same (recalled.release, expected.release), "release recalled incorrectly");
    expect (same (recalled.sub, expected.sub), "sub level recalled incorrectly");
    expect (recalled.range == expected.range, "DCO range recalled incorrectly");
    expect (recalled.saw == expected.saw, "saw switch recalled incorrectly");
    expect (recalled.pulse == expected.pulse, "pulse switch recalled incorrectly");
    expect (recalled.pwmSource == expected.pwmSource, "PWM source recalled incorrectly");
    expect (recalled.vcaMode == expected.vcaMode, "VCA mode recalled incorrectly");
    expect (recalled.envPolarity == expected.envPolarity,
            "envelope polarity recalled incorrectly");
    expect (recalled.highPass == expected.highPass, "high-pass recalled incorrectly");
    expect (recalled.chorus == expected.chorus, "chorus mode recalled incorrectly");

    for (std::size_t index = 0; index < performanceValues.size(); ++index)
    {
        const auto* id = performanceValues[index].first;
        expect (parameterValue (processor, id) == storedPerformanceValues[index],
                std::string ("patch recall moved non-patch control ") + id);
    }
}

void testRandomizerPreservesQualityAndLevel()
{
    YouKnowAudioProcessor processor;
    const float volume = parameterValue (processor, parameters::volume);
    const float voices = parameterValue (processor, parameters::polyphony);
    const float quality = parameterValue (processor, parameters::quality);
    const float aging = parameterValue (processor, parameters::aging);
    const float vcfTanh = parameterValue (processor, parameters::vcfTanhMode);
    const float vcfFastEarly = parameterValue (
        processor, parameters::vcfFastEarlyMode);

    processor.randomizeParameters (1.0f);

    expect (std::abs (parameterValue (processor, parameters::volume) - volume) < 1.0e-4f,
            "the randomiser moved the output level");
    expect (std::abs (parameterValue (processor, parameters::polyphony) - voices) < 1.0e-4f,
            "the randomiser moved the voice count");
    expect (std::abs (parameterValue (processor, parameters::quality) - quality) < 1.0e-4f,
            "the randomiser moved a quality setting");
    expect (std::abs (parameterValue (processor, parameters::aging) - aging) < 1.0e-4f,
            "the randomiser aged the instrument");
    expect (std::abs (parameterValue (processor, parameters::vcfTanhMode) - vcfTanh)
                < 1.0e-4f,
            "the randomiser moved the VCF tanh setting");
    expect (std::abs (parameterValue (
                         processor, parameters::vcfFastEarlyMode)
                     - vcfFastEarly) < 1.0e-4f,
            "the randomiser moved the VCF Fast Early setting");

    // A subtle randomisation cannot move a boolean through its one-step range.
    // In particular, it must not treat the valid I+II pair as a state to repair.
    YouKnowAudioProcessor both;
    setParameterValue (both, parameters::chorusI, 1.0f);
    setParameterValue (both, parameters::chorusII, 1.0f);
    both.randomizeParameters (0.1f);
    expect (parameterValue (both, parameters::chorusI) > 0.5f
                && parameterValue (both, parameters::chorusII) > 0.5f,
            "the randomiser collapsed I+II to Chorus II");
}

void testBusLayoutsAndTail()
{
    YouKnowAudioProcessor processor;
    const auto stereoInstrument = processor.getBusesLayout();
    expect (processor.isBusesLayoutSupported (stereoInstrument),
            "the declared zero-input/stereo-output layout was rejected");

    // The L/MONO jack is a real output of the instrument, so a mono host bus
    // is a supported layout; what it carries is checked in
    // testMonoBusCarriesTheLMonoJackFold.
    auto monoInstrument = stereoInstrument;
    monoInstrument.outputBuses.set (0, juce::AudioChannelSet::mono());
    expect (processor.isBusesLayoutSupported (monoInstrument),
            "the instrument rejected the mono output the L/MONO jack provides");

    auto audioInput = stereoInstrument;
    audioInput.inputBuses.add (juce::AudioChannelSet::stereo());
    expect (! processor.isBusesLayoutSupported (audioInput),
            "the instrument accepted an unsupported audio input");

    expect (std::isinf (processor.getTailLengthSeconds()),
            "the continuous modelled chorus noise is not reported as an infinite tail");
    expect (processor.acceptsMidi() && ! processor.producesMidi(),
            "the instrument's MIDI input/output capabilities are wrong");
}

void testMonoBusCarriesTheLMonoJackFold()
{
    // Service Notes p. 15: with one plug inserted, the unplugged jack's
    // normally-closed contact ties the two 2.2 kOhm-fed jack nodes together,
    // so the L/MONO jack carries the mean of the two channels and never one
    // of them alone. Chorus I is what makes the two channels differ, so a fold
    // that took either side by itself would show against the stereo render.
    // The final block is larger than the prepared size, which is the case the
    // mono path has to render in pieces.
    YouKnowAudioProcessor stereo;
    YouKnowAudioProcessor mono;
    const auto configure = [] (YouKnowAudioProcessor& processor, int outputs)
    {
        setParameterValue (processor, parameters::chorusI, 1.0f);
        setParameterValue (processor, parameters::chorusII, 0.0f);
        processor.setPlayConfigDetails (0, outputs, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
    };
    configure (stereo, 2);
    configure (mono, 1);
    expect (mono.getTotalNumOutputChannels() == 1,
            "the mono main output bus was not adopted");

    float channelDifference = 0.0f;
    float foldDifference = 0.0f;
    float peak = 0.0f;
    constexpr int blocks = 24;
    for (int block = 0; block < blocks; ++block)
    {
        const int samples = block == blocks - 1 ? 3 * blockSize + 17 : blockSize;
        juce::AudioBuffer<float> stereoAudio (2, samples);
        juce::AudioBuffer<float> monoAudio (1, samples);
        juce::MidiBuffer stereoMidi;
        juce::MidiBuffer monoMidi;
        if (block == 0)
        {
            stereoMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            monoMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        }
        stereo.processBlock (stereoAudio, stereoMidi);
        mono.processBlock (monoAudio, monoMidi);
        expect (bufferIsFinite (stereoAudio) && bufferIsFinite (monoAudio),
                "a mono-bus fixture emitted non-finite audio");
        for (int i = 0; i < samples; ++i)
        {
            const float left = stereoAudio.getSample (0, i);
            const float right = stereoAudio.getSample (1, i);
            channelDifference = std::max (channelDifference,
                                          std::abs (left - right));
            foldDifference = std::max (
                foldDifference,
                std::abs (monoAudio.getSample (0, i) - 0.5f * (left + right)));
            peak = std::max (peak, std::abs (monoAudio.getSample (0, i)));
        }
    }
    expect (peak > 1.0e-3f, "the mono bus produced silence");
    expect (channelDifference > 1.0e-3f,
            "the chorus fixture did not separate the two channels, so the fold "
            "was not tested");
    expect (foldDifference <= 1.0e-6f,
            "the mono bus is not the mean of the two jack-board channels");
    stereo.releaseResources();
    mono.releaseResources();
}

void testBypassSilencesOutputAndKeepsMidiStateMoving()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::attack, 0.0f);
    setParameterValue (processor, parameters::release, 0.0f);
    setParameterValue (processor, parameters::chorusI, 0.0f);
    setParameterValue (processor, parameters::chorusII, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer noteOn;
    noteOn.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    processor.processBlock (buffer, noteOn);
    expect (bufferPeak (buffer) > 0.0f,
            "the bypass fixture produced no sound before bypass");

    juce::MidiBuffer noteOff;
    noteOff.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    for (int block = 0; block < 4; ++block)
    {
        buffer.clear();
        processor.processBlockBypassed (buffer, noteOff);
        expect (bufferPeak (buffer) == 0.0f,
                "a bypassed instrument emitted audio");
        expect (noteOff.isEmpty(),
                "a bypassed instrument passed input MIDI through despite declaring no MIDI output");
    }
    expect (processor.getActiveVoiceCount() == 0,
            "a note-off received during bypass left a stuck voice");

    juce::MidiBuffer nextNote;
    nextNote.addEvent (juce::MidiMessage::noteOn (1, 67, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, nextNote);
    expect (bufferPeak (buffer) > 0.0f,
            "the instrument did not resume after bypass");
    processor.releaseResources();
}

void testHostResetClearsRuntimeStateWithoutUnpreparing()
{
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (1);
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::release, 1.0f);
    setParameterValue (processor, parameters::chorusI, 0.0f);
    setParameterValue (processor, parameters::chorusII, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer note;
    note.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    processor.processBlock (buffer, note);
    expect (processor.getActiveVoiceCount() > 0,
            "the host-reset fixture did not start a voice");

    processor.reset();
    expect (processor.isEngineReady(),
            "host reset unprepared an otherwise running processor");
    expect (processor.getCurrentProgram() == 1,
            "host reset changed the selected program");
    expect (processor.getActiveVoiceCount() == 0,
            "host reset left an active voice behind");

    const float resetFloor = idleNoiseFloor ([] (YouKnowAudioProcessor& reference)
    {
        setParameterValue (reference, parameters::sustain, 1.0f);
        setParameterValue (reference, parameters::release, 1.0f);
        setParameterValue (reference, parameters::chorusI, 0.0f);
        setParameterValue (reference, parameters::chorusII, 0.0f);
    }, 4);

    juce::MidiBuffer empty;
    buffer.clear();
    processor.processBlock (buffer, empty);
    expect (bufferPeak (buffer) <= warmIdleFloorBound (processor, resetFloor),
            "old voice or delay state resumed after host reset");

    juce::MidiBuffer nextNote;
    nextNote.addEvent (juce::MidiMessage::noteOn (1, 67, 1.0f), 0);
    processor.processBlock (buffer, nextNote);
    expect (bufferPeak (buffer) > 0.0f,
            "the processor could not play after host reset");
    processor.releaseResources();
}

// A host reset is what Cubase, Reaper and Logic issue on every transport stop
// and locate. It clears what is sounding; it is not a power cycle, and the
// modelled chassis does not return to ambient because the transport did. Before
// this was separated the warm-up restarted from zero at every stop, so the 900 s
// law never ran in a normal editing session and an offline bounce and a long
// real-time pass rendered different filter headroom from the same patch.
void testHostResetKeepsTheModelledChassisWarm()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::sustain, 1.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer note;
    note.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    processor.processBlock (buffer, note);
    juce::MidiBuffer empty;
    // Enough audio for the warm-up to leave ambient by more than the
    // comparison tolerance below.
    for (int block = 0; block < 400; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, empty);
    }

    const float warmed = processor.getTemperatureForDisplay();
    expect (warmed > 25.0f + 1.0e-3f,
            "the warm-up fixture never left ambient");

    processor.reset();
    expect (processor.getTemperatureForDisplay() >= warmed - 1.0e-4f,
            "a host transport stop cooled the modelled chassis back to ambient");
    expect (processor.getActiveVoiceCount() == 0,
            "the host reset left an active voice behind");

    // It still has to be a reset: the note is gone and the output is back to
    // the instrument's own noise floor.
    const float warmFloor = idleNoiseFloor ([] (YouKnowAudioProcessor& reference)
    {
        setParameterValue (reference, parameters::sustain, 1.0f);
    }, 4);

    buffer.clear();
    processor.processBlock (buffer, empty);
    expect (bufferPeak (buffer) <= warmIdleFloorBound (processor, warmFloor),
            "a voice survived the host reset that kept the chassis warm");
    // And it keeps advancing from where it was rather than from zero.
    for (int block = 0; block < 8; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, empty);
    }
    expect (processor.getTemperatureForDisplay() > warmed,
            "the warm-up did not resume after a host reset");

    // prepareToPlay is the cold path and still is: that one is a power cycle.
    processor.prepareToPlay (sampleRate, blockSize);
    expect (std::abs (processor.getTemperatureForDisplay() - 25.0f) < 1.0e-4f,
            "preparing the processor no longer starts the chassis from ambient");
    processor.releaseResources();
}

// The oscilloscope draws the instrument's output, so a bypassed instrument has
// to draw silence. The render deliberately keeps running behind the bypass to
// keep MIDI state moving; the trace used to show that hidden audio at full
// amplitude while the host received nothing.
void testBypassedTelemetryShowsTheSilenceTheHostReceives()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::attack, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer note;
    note.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, note);
    std::array<float, 256> scope {};
    processor.getOscilloscopeBuffer (scope);
    const auto scopePeak = [&scope]
    {
        float peak = 0.0f;
        for (const float value : scope)
            peak = juce::jmax (peak, std::abs (value));
        return peak;
    };
    expect (scopePeak() > 0.0f,
            "the bypass telemetry fixture drew no trace before bypass");

    juce::MidiBuffer empty;
    // One whole ring's worth of bypassed audio, so nothing pre-bypass remains.
    const int blocksToFillRing = 1 + static_cast<int> (scope.size()) / blockSize;
    for (int block = 0; block < blocksToFillRing; ++block)
    {
        buffer.clear();
        processor.processBlockBypassed (buffer, empty);
        expect (bufferPeak (buffer) == 0.0f,
                "a bypassed instrument emitted audio");
    }
    processor.getOscilloscopeBuffer (scope);
    expect (scopePeak() == 0.0f,
            "the panel drew the audio the bypass had already thrown away");
    // The lamps and meters describe the same output the trace does.
    expect (processor.getActiveVoiceCount() == 0
                && processor.getVoiceMaskForDisplay() == 0
                && processor.getEnvelopeForDisplay() == 0.0f,
            "a bypassed instrument still lights a voice lamp and drives the "
            "envelope meter");
    // The chassis is still powered, so its own readouts keep reporting.
    expect (processor.getTemperatureForDisplay() >= 25.0f,
            "bypass stopped the chassis readout");

    // The engine kept running behind the bypass, so the note is still held and
    // comes back the moment the host stops bypassing -- lamps included.
    buffer.clear();
    processor.processBlock (buffer, empty);
    expect (bufferPeak (buffer) > 0.0f,
            "the held note did not resume after bypass");
    expect (processor.getActiveVoiceCount() > 0
                && processor.getVoiceMaskForDisplay() != 0,
            "the voice lamps did not come back when the bypass was released");
    processor.releaseResources();
}

// releaseResources is a teardown: a device change, a deactivated track, a
// closed project. The editor may still be open, and it drew the last block's
// voice lamps, envelope meter and trace beside its own STANDBY legend.
void testReleaseResourcesRetiresThePanelReadouts()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::sustain, 1.0f);
    setParameterValue (processor, parameters::attack, 0.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer note;
    note.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buffer.clear();
    processor.processBlock (buffer, note);
    juce::MidiBuffer empty;
    for (int block = 0; block < 4; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, empty);
    }
    expect (processor.getActiveVoiceCount() > 0
                && processor.getVoiceMaskForDisplay() != 0
                && processor.getEnvelopeForDisplay() > 0.0f,
            "the teardown fixture had nothing on the panel to retire");

    processor.releaseResources();
    expect (! processor.isEngineReady(),
            "releaseResources left the engine reporting ready");
    expect (processor.getActiveVoiceCount() == 0,
            "a torn-down instrument still reports a sounding voice");
    expect (processor.getVoiceMaskForDisplay() == 0,
            "a torn-down instrument still lights a voice lamp");
    expect (processor.getEnvelopeForDisplay() == 0.0f,
            "a torn-down instrument still drives the envelope meter");
    std::array<float, 256> scope {};
    processor.getOscilloscopeBuffer (scope);
    float peak = 0.0f;
    for (const float value : scope)
        peak = juce::jmax (peak, std::abs (value));
    expect (peak == 0.0f,
            "a torn-down instrument left a frozen trace on the oscilloscope");
}

void testHostResetDoesNotWaitForTheUiKeyboard()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    struct BlockingKeyboardListener final : juce::MidiKeyboardState::Listener
    {
        void handleNoteOn (juce::MidiKeyboardState*, int, int, float) override
        {
            holdingKeyboardLock.store (true, std::memory_order_release);
            while (! releaseKeyboardLock.load (std::memory_order_acquire))
                std::this_thread::yield();
        }

        void handleNoteOff (juce::MidiKeyboardState*, int, int, float) override {}

        std::atomic<bool> holdingKeyboardLock { false };
        std::atomic<bool> releaseKeyboardLock { false };
    } listener;

    processor.keyboardState.addListener (&listener);
    std::thread keyboardThread ([&]
    {
        processor.keyboardState.noteOn (1, 60, 1.0f);
    });

    const double lockDeadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
    while (! listener.holdingKeyboardLock.load (std::memory_order_acquire)
           && juce::Time::getMillisecondCounterHiRes() < lockDeadline)
        std::this_thread::yield();
    const bool held =
        listener.holdingKeyboardLock.load (std::memory_order_acquire);
    expect (held, "the reset regression did not hold the UI keyboard lock");

    std::atomic<bool> resetFinished { false };
    std::thread resetThread ([&]
    {
        processor.reset();
        resetFinished.store (true, std::memory_order_release);
    });

    const double resetDeadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
    while (! resetFinished.load (std::memory_order_acquire)
           && juce::Time::getMillisecondCounterHiRes() < resetDeadline)
        std::this_thread::yield();
    expect (resetFinished.load (std::memory_order_acquire),
            "host reset waited on the UI keyboard's message-thread lock");

    // Always release before joining: on the unfixed implementation the reset
    // thread is waiting for this listener, and the regression must fail rather
    // than hang the whole test process.
    listener.releaseKeyboardLock.store (true, std::memory_order_release);
    keyboardThread.join();
    resetThread.join();
    processor.keyboardState.removeListener (&listener);
    processor.releaseResources();
}

// The owner's Patch Selection table is zero based: 0..63 are A11..A88 and
// 64..127 are B11..B88. Exercise every address so no row/column transposition
// or compact-bank remnant can hide between boundary fixtures.
void testProgramChangeRecallsEveryHardwareSlot()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    constexpr float volume = 0.413f;
    constexpr float portamento = 0.271f;
    setParameterValue (processor, parameters::volume, volume);
    setParameterValue (processor, parameters::outputTrimDb, 7.25f);
    setParameterValue (processor, parameters::portamento, portamento);
    setParameterValue (processor, parameters::vcfFastEarlyMode, 1.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    for (int midiProgram = 0; midiProgram < presets::presetCount; ++midiProgram)
    {
        const int hostProgram = midiProgram + 1;
        const auto& preset =
            presets::factoryBank()[static_cast<std::size_t> (midiProgram)];
        // Make the current panel different first, so matching the program index
        // alone cannot hide a recall which failed to move its controls.
        setParameterValue (processor, parameters::cutoff, 0.001f);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::programChange (16, midiProgram), 0);
        buffer.clear();
        processor.processBlock (buffer, midi);
        expect (midi.isEmpty(),
                std::string ("incoming Program Change was echoed for ")
                    + preset.number);

        // Parameter and host-program writes happen only on the message side.
        processor.flushPendingMidiEvents();
        expect (processor.getCurrentProgram() == hostProgram,
                std::string ("wrong host program for MIDI Program Change ")
                    + std::to_string (midiProgram));
        expect (processor.getProgramName (hostProgram)
                    .startsWith (preset.number),
                std::string ("wrong numbered patch for MIDI Program Change ")
                    + std::to_string (midiProgram));

        std::array<std::uint8_t, sysex::toneByteCount> recalled {}, expected {};
        sysex::toneBytesFromPatch (processor.currentPatch(), recalled.data());
        sysex::toneBytesFromPatch (processor.programPatch (hostProgram),
                                   expected.data());
        expect (recalled == expected,
                std::string ("Program Change did not recall the full patch ")
                    + preset.number);
        expect (std::abs (parameterValue (processor, parameters::volume) - volume)
                    < 1.0e-4f,
                "Program Change moved non-patch volume");
        expect (std::abs (parameterValue (processor, parameters::outputTrimDb) - 7.25f)
                    < 1.0e-4f,
                "Program Change moved non-patch output trim");
        expect (std::abs (parameterValue (processor, parameters::portamento)
                         - portamento) < 1.0e-4f,
                "Program Change moved non-patch portamento");
        expect (std::abs (parameterValue (
                             processor, parameters::vcfFastEarlyMode) - 1.0f)
                    < 1.0e-4f,
                "Program Change moved the VCF Fast Early setting");
        expect (processor.currentProgramIsEdited(),
                "hardware Program Change hid retained product-control edits");
    }

    processor.releaseResources();
}

// Hosts may deliver a Program Change and a note in the same offline block
// without running the message loop between them. The tone must change at the
// event's sample, while the APVTS and host selector catch up later on the
// message thread. In particular, that later reflection must not pull an active
// voice back to the old panel snapshot for one block.
void testProgramChangeAffectsFollowingNoteWithoutTheMessageThread()
{
    constexpr int midiProgram = 2; // A13, host program index 3, chorus off.
    constexpr int hostProgram = 3;
    constexpr float retainedTrimDb = -3.0f;

    YouKnowAudioProcessor midiDriven;
    YouKnowAudioProcessor reference;
    reference.setCurrentProgram (hostProgram);

    for (auto* processor : { &midiDriven, &reference })
    {
        // Atomic host recall is the Direct policy; Original sends the tone
        // through the ROM and cannot equal an already-prepared reference.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        // The reference used a complete product recall; hardware Program
        // Change only recalls its tone and retains the player's output trim.
        // Match that performance setting before comparing their audio.
        setParameterValue (*processor, parameters::outputTrimDb, retainedTrimDb);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> midiBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    float difference = 0.0f;
    float peak = 0.0f;

    for (int block = 0; block < 16; ++block)
    {
        juce::MidiBuffer midi, referenceMidi;
        if (block == 0)
        {
            midi.addEvent (juce::MidiMessage::programChange (1, midiProgram), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
            referenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
        }

        midiBuffer.clear();
        referenceBuffer.clear();
        midiDriven.processBlock (midiBuffer, midi);
        reference.processBlock (referenceBuffer, referenceMidi);
        difference = std::max (
            difference, maximumBufferDifference (midiBuffer, referenceBuffer));
        peak = std::max (peak, bufferPeak (referenceBuffer));

        if (block == 5)
        {
            expect (midiDriven.getCurrentProgram() == 0,
                    "Program Change reached the host selector without a message tick");
            midiDriven.flushPendingMidiEvents();
            expect (midiDriven.getCurrentProgram() == hostProgram,
                    "the deferred host selector missed the Program Change");
            expect (parameterValue (midiDriven, parameters::outputTrimDb) == retainedTrimDb,
                    "deferred Program Change reflection replaced the player's output trim");
        }
    }

    expect (peak > 0.001f,
            "same-block Program Change regression rendered silence");
    expect (difference < 1.0e-6f,
            "Program Change did not affect the following note at its sample, or its "
            "later host reflection reverted the DSP");

    midiDriven.releaseResources();
    reference.releaseResources();
}

// JUCE explicitly permits zero-frame callbacks, and their MIDI buffer still
// describes real state transitions. A stopped/offline host can use one to send
// a preset selection followed by a hardware control edit; neither may vanish
// merely because there are no samples to render.
void testZeroSampleBlockStillHandlesProgramAndSysEx()
{
    constexpr int hostProgram = 3; // MIDI program 2, A13.
    constexpr int cutoffByte = 19;
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    std::array<std::uint8_t, sysex::parameterMessageBytes> raw {};
    const auto written = sysex::writeParameterMessage (
        static_cast<int> (sysex::ToneParameter::VcfFreq), cutoffByte, 0,
        raw.data(), raw.size());
    expect (written == raw.size(),
            "could not build the zero-sample SysEx fixture");

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::programChange (1, 2), 0);
    // Deliberately outside the nonexistent audio range. processBlock must map
    // it to timestamp zero while retaining its order after Program Change.
    midi.addEvent (juce::MidiMessage::createSysExMessage (
                       raw.data() + 1, static_cast<int> (written) - 2),
                   27);
    juce::AudioBuffer<float> zeroSamples (2, 0);
    processor.processBlock (zeroSamples, midi);
    expect (midi.isEmpty(),
            "zero-sample callback echoed its input instead of consuming it");

    processor.flushPendingMidiEvents();
    expect (processor.getCurrentProgram() == hostProgram,
            "zero-sample Program Change was discarded");
    auto expected = processor.programPatch (hostProgram);
    expect (sysex::applyParameter (
                expected, static_cast<int> (sysex::ToneParameter::VcfFreq),
                cutoffByte),
            "could not build the zero-sample expected tone");
    std::array<std::uint8_t, sysex::toneByteCount> reflected {}, wanted {};
    sysex::toneBytesFromPatch (processor.currentPatch(), reflected.data());
    sysex::toneBytesFromPatch (expected, wanted.data());
    expect (reflected == wanted,
            "zero-sample SysEx did not apply after Program Change");

    processor.releaseResources();
}

// The JUCE-free suite checks legends fit using a deliberately conservative
// width model, because it has to run on a machine with no fonts. This is the
// check that makes relying on that model safe: it asks the real typeface, at
// the real size, whether each legend actually draws inside its box. If the
// model ever drifts optimistic, this fails on the macOS runner.
// A patch dump has to reach the parameters, and the parameters have to come
// back out as a message the hardware would accept. The DSP suite proves the
// byte layout; this proves the plug-in is actually wired to it.
void testSysExPatchRoundTripsThroughTheParameters()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);
    setParameterValue (processor, parameters::vcfFastEarlyMode, 1.0f);

    sysex::Patch sent {};
    sent.cutoff = 0.25f;
    sent.resonance = 0.75f;
    sent.attack = 0.5f;
    sent.range = DcoRange::Four;
    sent.saw = false;
    sent.pulse = true;
    sent.vcaMode = VcaMode::Gate;
    sent.highPass = HighPassMode::Boost;
    sent.chorus = ChorusMode::One;

    std::array<std::uint8_t, sysex::patchMessageBytes> raw {};
    const auto written = sysex::writePatchMessage (sent, 0, raw.data(), raw.size());
    expect (written > 0, "could not build a patch message");

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::createSysExMessage (
                       raw.data() + 1, static_cast<int> (written) - 2),
                   0);
    // Leave a newer-build compatibility id change pending while the full patch
    // arrives. The full SysEx is later and must own its stored chorus setting;
    // the assign-mode compatibility id is deliberately unrelated to a patch.
    setParameterValue (processor, parameters::legacyChorus, 2.0f);
    juce::AudioBuffer<float> buffer (2, blockSize);
    buffer.clear();
    processor.processBlock (buffer, midi);

    // The patch is staged for the message thread; drain it here so the test is
    // deterministic rather than dependent on a message loop it does not run.
    processor.flushPendingMidiEvents();
    processor.forwardLegacyModeParametersForTest();

    expect (std::abs (parameterValue (processor, parameters::cutoff) - 0.25f) < 0.01f,
            "a patch dump did not reach the cutoff parameter");
    expect (std::abs (parameterValue (processor, parameters::resonance) - 0.75f) < 0.01f,
            "a patch dump did not reach the resonance parameter");
    expect (parameterValue (processor, parameters::saw) < 0.5f,
            "a patch dump did not clear the saw switch");
    expect (parameterValue (processor, parameters::pulse) > 0.5f,
            "a patch dump did not set the pulse switch");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f,
            "a patch dump did not engage chorus I");
    expect (parameterValue (processor, parameters::chorusII) < 0.5f,
            "a patch dump engaged chorus II as well as I");
    expect (std::abs (parameterValue (
                         processor, parameters::vcfFastEarlyMode) - 1.0f)
                < 1.0e-6f,
            "a SysEx patch moved the VCF Fast Early setting");

    // Straight back out again.
    const auto emitted = processor.currentPatchAsSysEx (0);
    expect (emitted.isSysEx(), "the current patch did not come back out as sysex");
    sysex::Patch returned {};
    int channel = -1;
    expect (sysex::readPatchMessage (emitted.getRawData(),
                                     static_cast<std::size_t> (emitted.getRawDataSize()),
                                     returned, channel),
            "the emitted message was not readable");
    expect (returned.range == DcoRange::Four, "the range did not survive the trip out");
    expect (returned.vcaMode == VcaMode::Gate, "the VCA mode did not survive");
    expect (returned.highPass == HighPassMode::Boost, "the high-pass did not survive");
    expect (returned.chorus == ChorusMode::One, "the chorus mode did not survive");

    // I+II is a live four-state panel setting even though the hardware tone
    // memory cannot store it. Export degrades the file to II without changing
    // the session's authoritative pair.
    setParameterValue (processor, parameters::chorusII, 1.0f);
    expect (processor.currentPatch().chorus == ChorusMode::OneTwo,
            "the current patch did not expose automated I+II");
    const auto bothEmitted = processor.currentPatchAsSysEx (0);
    sysex::Patch bothReturned {};
    expect (sysex::readPatchMessage (
                bothEmitted.getRawData(),
                static_cast<std::size_t> (bothEmitted.getRawDataSize()),
                bothReturned, channel),
            "the I+II export was not readable");
    expect (bothReturned.chorus == ChorusMode::Two,
            "the unstorable I+II export did not degrade to Chorus II");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "exporting I+II changed the live chorus pair");

    processor.releaseResources();
}

void testHardwarePatchFramingReachesLiveAndFilePaths()
{
    // A literal Manual dump from the real-unit calibration MIDI, independent
    // of our writer. The marker at byte four must never become LFO Rate.
    const std::vector<std::uint8_t> manual {
        0xf0, 0x41, 0x31, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
        0x00, 0x40, 0x00, 0x00, 0x7f, 0x00, 0x00, 0x21, 0x14, 0xf7
    };
    auto numbered = manual;
    numbered[2] = 0x30;
    numbered[3] = 15;
    numbered[4] = 127;
    auto legacy = numbered;
    legacy.erase (legacy.begin() + 4);
    for (const auto& message : { manual, numbered, legacy })
    {
        YouKnowAudioProcessor processor;
        processor.prepareToPlay (sampleRate, blockSize);
        juce::AudioBuffer<float> buffer (2, blockSize);
        buffer.clear();
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::createSysExMessage (
            message.data() + 1, static_cast<int> (message.size()) - 2), 0);
        processor.processBlock (buffer, midi);
        processor.flushPendingMidiEvents();
        std::array<std::uint8_t, sysex::toneByteCount> tone {};
        sysex::toneBytesFromPatch (processor.currentPatch(), tone.data());
        expect (std::equal (tone.begin(), tone.end(), manual.begin() + 5),
                "hardware/legacy MIDI framing shifted or discarded the tone bytes");
        expect (processor.sysExMidiChannel() == message[3],
                "hardware/legacy MIDI framing lost its channel");

        // The same input must survive file import and export to a documented
        // Manual frame, even when the original named a program or was legacy.
        setParameterValue (processor, parameters::cutoff, 1.0f);
        int count = 0;
        expect (processor.importPatchSysExBytes (
                    message.data(), message.size(), count) && count == 1,
                "hardware/legacy full-tone file did not import");
        const auto exported = processor.currentPatchAsSysEx (message[3]);
        expect (exported.getRawDataSize() == 24
                    && exported.getRawData()[2] == 0x31
                    && exported.getRawData()[3] == message[3]
                    && exported.getRawData()[4] == 0
                    && std::equal (manual.begin() + 5, manual.end(),
                                   exported.getRawData() + 5),
                "hardware/legacy file did not export as the documented Manual tone");
        processor.releaseResources();
    }
}

// A .syx file is the live stream written to disk. The importer must find the
// instrument's patches anywhere in a longer stream, apply exactly the first
// -- a bank file must not silently keep only its last patch -- and adopt the
// file's channel so later exports answer on it.
void testPatchFileImportAppliesFirstPatchAndCountsTheRest()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    sysex::Patch first {};
    first.cutoff = 0.25f;
    first.resonance = 0.75f;
    first.chorus = ChorusMode::One;
    sysex::Patch second {};
    second.cutoff = 0.9f;

    // A realistic file: leading SysEx from another maker, both patches on
    // channel 3, and trailing bytes whose frame never closes.
    std::vector<std::uint8_t> file { 0xf0, 0x7e, 0x01, 0x02, 0xf7, 0x42 };
    std::array<std::uint8_t, sysex::patchMessageBytes> raw {};
    auto written = sysex::writePatchMessage (first, 3, raw.data(), raw.size());
    expect (written > 0, "could not build the first patch message");
    file.insert (file.end(), raw.begin(),
                 raw.begin() + static_cast<std::ptrdiff_t> (written));
    written = sysex::writePatchMessage (second, 3, raw.data(), raw.size());
    expect (written > 0, "could not build the second patch message");
    file.insert (file.end(), raw.begin(),
                 raw.begin() + static_cast<std::ptrdiff_t> (written));
    file.push_back (0xf0);
    file.push_back (0x41);

    int patchesFound = 0;
    expect (processor.importPatchSysExBytes (file.data(), file.size(),
                                             patchesFound),
            "a file carrying two patches did not import");
    expect (patchesFound == 2, "the importer miscounted the file's patches");
    expect (std::abs (parameterValue (processor, parameters::cutoff) - 0.25f)
                < 0.01f,
            "the file's first patch did not reach the cutoff parameter");
    expect (std::abs (parameterValue (processor, parameters::resonance) - 0.75f)
                < 0.01f,
            "the file's first patch did not reach the resonance parameter");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f,
            "the file's first patch did not engage chorus I");
    expect (processor.sysExMidiChannel() == 3,
            "the import did not adopt the file's channel");

    // And straight back out on the adopted channel.
    const auto emitted =
        processor.currentPatchAsSysEx (processor.sysExMidiChannel());
    sysex::Patch returned {};
    int channel = -1;
    expect (sysex::readPatchMessage (
                emitted.getRawData(),
                static_cast<std::size_t> (emitted.getRawDataSize()),
                returned, channel),
            "the emitted message was not readable");
    expect (channel == 3, "the emitted dump did not answer on the imported channel");
    expect (returned.chorus == ChorusMode::One,
            "the applied tone did not come back out");

    int nothingFound = -1;
    const std::array<std::uint8_t, 5> foreign { 0xf0, 0x7e, 0x01, 0x02, 0xf7 };
    expect (!processor.importPatchSysExBytes (foreign.data(), foreign.size(),
                                              nothingFound),
            "a foreign-only file claimed to import");
    expect (nothingFound == 0, "a foreign-only file counted patches");

    // A new F0 abandons an incomplete message in a MIDI stream. A damaged
    // prefix must not consume the first valid patch's terminating F7.
    file.insert (file.begin(), { 0xf0, 0x41, 0x31, 0x00 });
    file.insert (file.begin() + 10, { 0xf0, 0x41 });
    patchesFound = 0;
    expect (processor.importPatchSysExBytes (file.data(), file.size(),
                                             patchesFound)
                && patchesFound == 2,
            "an interrupted SysEx prefix swallowed a later valid patch");

    processor.releaseResources();
}

void testPatchFileImportSeparatesRealTimeBytesFromToneFrames()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    // Independent hardware Manual fixture; the second patch deliberately has
    // a different tone and channel, exposing a silently skipped first patch.
    const std::vector<std::uint8_t> manual {
        0xf0, 0x41, 0x31, 0x03, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
        0x00, 0x40, 0x00, 0x00, 0x7f, 0x00, 0x00, 0x21, 0x14, 0xf7
    };
    auto numbered = manual;
    numbered[2] = 0x30;
    numbered[4] = 127;
    auto legacy = numbered;
    legacy.erase (legacy.begin() + 4);
    auto second = manual;
    second[3] = 9;
    second[10] = 127;

    const auto expectTone = [&] (const std::vector<std::uint8_t>& expected,
                                 const std::string& context) {
        std::array<std::uint8_t, sysex::toneByteCount> actual {};
        sysex::toneBytesFromPatch (processor.currentPatch(), actual.data());
        expect (std::equal (actual.begin(), actual.end(),
                            expected.end() - sysex::toneByteCount - 1),
                context + " changed the imported tone bytes");
        expect (processor.sysExMidiChannel() == expected[3],
                context + " adopted the wrong patch channel");
    };
    const auto expectFirstPatch = [&] (std::vector<std::uint8_t> stream,
                                       const std::string& context) {
        stream.insert (stream.end(), second.begin(), second.end());
        int count = -1;
        expect (processor.importPatchSysExBytes (stream.data(), stream.size(), count)
                    && count == 2,
                context + " discarded or miscounted a valid patch");
        expectTone (manual, context);
    };

    for (const auto& message : { manual, numbered, legacy })
    {
        // Include both outside boundaries and every boundary inside each
        // supported frame, including immediately after F0 and before F7.
        for (std::size_t gap = 0; gap <= message.size(); ++gap)
            for (int realTime = 0xf8; realTime <= 0xff; ++realTime)
            {
                auto interrupted = message;
                interrupted.insert (interrupted.begin()
                                        + static_cast<std::ptrdiff_t> (gap),
                                    static_cast<std::uint8_t> (realTime));
                expectFirstPatch (interrupted,
                    "real-time " + std::to_string (realTime) + " at gap "
                        + std::to_string (gap) + " of "
                        + std::to_string (message.size()) + "-byte frame");
            }

        std::vector<std::uint8_t> interrupted;
        for (const auto byte : message)
        {
            interrupted.push_back (byte);
            interrupted.insert (interrupted.end(), { 0xf8, 0xfa, 0xfe, 0xff });
        }
        expectFirstPatch (interrupted, "multiple real-time bytes at every gap");
        interrupted.insert (interrupted.begin(), { 0xf0, 0x41, 0xf8, 0x31, 0x00 });
        expectFirstPatch (interrupted, "nested F0 after an interrupted prefix");
    }

    const auto expectRejectedThenRecover = [&] (
        std::vector<std::uint8_t> malformed, const std::string& context) {
        processor.applyPatch (sysex::patchFromToneBytes (manual.data() + 5));
        const int channelBefore = processor.sysExMidiChannel();
        int count = -1;
        expect (!processor.importPatchSysExBytes (
                    malformed.data(), malformed.size(), count) && count == 0,
                context + " was accepted as a patch");
        std::array<std::uint8_t, sysex::toneByteCount> actual {};
        sysex::toneBytesFromPatch (processor.currentPatch(), actual.data());
        expect (std::equal (actual.begin(), actual.end(), manual.begin() + 5)
                    && processor.sysExMidiChannel() == channelBefore,
                context + " changed the panel or reply channel");
        malformed.insert (malformed.end(), second.begin(), second.end());
        expect (processor.importPatchSysExBytes (
                    malformed.data(), malformed.size(), count) && count == 1,
                context + " swallowed the following valid patch");
        expectTone (second, context + " recovery");
    };

    for (const auto& message : { manual, numbered, legacy })
    {
        auto overlong = message;
        // Two extra data bytes make even the 23-byte legacy form too long.
        overlong.insert (overlong.end() - 1, { 0x00, 0xf8, 0x00, 0xfe });
        expectRejectedThenRecover (overlong, "overlong frame with real-time bytes");
        auto truncated = message;
        truncated.pop_back();
        truncated.push_back (0xf8);
        expectRejectedThenRecover (truncated, "unterminated frame");
        for (int status = 0x80; status < 0xf7; ++status)
        {
            if (status == 0xf0)
                continue; // A new F0 restarts framing, covered above.
            auto malformed = message;
            malformed.insert (malformed.begin() + 6,
                              static_cast<std::uint8_t> (status));
            expectRejectedThenRecover (malformed,
                "non-real-time status " + std::to_string (status));
        }
    }

    auto invalidManual = manual;
    invalidManual[4] = 1;
    invalidManual.insert (invalidManual.begin() + 1, 0xf8);
    expectRejectedThenRecover (invalidManual, "nonzero Manual marker");
    auto foreign = manual;
    foreign[1] = 0x43;
    foreign.insert (foreign.begin() + 1, 0xfe);
    expectRejectedThenRecover (foreign, "foreign manufacturer");
    auto invalidChannel = manual;
    invalidChannel[3] = 0x10;
    invalidChannel.insert (invalidChannel.end() - 1, 0xff);
    expectRejectedThenRecover (invalidChannel, "dirty channel nibble");

    processor.releaseResources();
}

void testLaterRecallSupersedesPendingMidi()
{
    for (const int recallKind : { 0, 1, 2 })
        for (const int eventCount : { 1, 70 })
        {
            YouKnowAudioProcessor pending, reference, selected;
            selected.setCurrentProgram (9);
            juce::MemoryBlock saved;
            selected.getStateInformation (saved);
            for (auto* processor : { &pending, &reference })
                processor->prepareToPlay (sampleRate, blockSize);

            // The second case also leaves a coalesced overflow mailbox. No
            // message-loop tick runs before the later explicit recall.
            juce::AudioBuffer<float> zero (2, 0);
            for (auto* processor : { &pending, &reference })
            {
                juce::MidiBuffer midi;
                for (int event = 0; event < eventCount; ++event)
                    midi.addEvent (juce::MidiMessage::programChange (1, 2), 0);
                processor->processBlock (zero, midi);
            }
            reference.flushPendingMidiEvents();
            for (auto* processor : { &pending, &reference })
            {
                if (recallKind == 0)
                    processor->setCurrentProgram (9);
                else if (recallKind == 1)
                    processor->setStateInformation (
                        saved.getData(), static_cast<int> (saved.getSize()));
                else
                    processor->applyPatch (selected.currentPatch());
            }
            const int selectedProgram = pending.getCurrentProgram();
            const auto expectedPatch = pending.currentPatch();
            if (eventCount > 1)
                pending.flushPendingMidiEvents();
            juce::AudioBuffer<float> actual (2, blockSize), expected (2, blockSize);
            for (auto* processor : { &pending, &reference })
            {
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
                processor->processBlock (processor == &pending ? actual : expected,
                                         midi);
            }
            expect (maximumBufferDifference (actual, expected) < 2.0e-5f,
                    "a pending MIDI shadow overrode a later explicit recall");

            pending.flushPendingMidiEvents();
            std::array<std::uint8_t, sysex::toneByteCount> actualTone {}, expectedTone {};
            sysex::toneBytesFromPatch (pending.currentPatch(), actualTone.data());
            sysex::toneBytesFromPatch (expectedPatch, expectedTone.data());
            expect (actualTone == expectedTone
                        && pending.getCurrentProgram() == selectedProgram,
                    "deferred MIDI reflection overwrote a later explicit recall");

            // New MIDI remains authoritative, including an all-parameter
            // overflow that must not resurrect the preceding program index.
            std::array<std::uint8_t, sysex::parameterMessageBytes> raw {};
            const auto written = sysex::writeParameterMessage (
                static_cast<int> (sysex::ToneParameter::VcfFreq), 23, 0,
                raw.data(), raw.size());
            juce::MidiBuffer later;
            for (int event = 0; event < 70; ++event)
                later.addEvent (juce::MidiMessage::createSysExMessage (
                    raw.data() + 1, static_cast<int> (written) - 2), 0);
            pending.processBlock (zero, later);
            pending.flushPendingMidiEvents();
            expect (std::abs (parameterValue (pending, parameters::cutoff)
                             - 23.0f / 127.0f) < 1.0e-5f,
                    "an explicit recall discarded newer MIDI parameter changes");
            expect (pending.getCurrentProgram() == selectedProgram,
                    "a later MIDI overflow resurrected a superseded program index");
        }
}

// SysEx has the same timing obligation as notes and Program Change. A full
// dump followed by a one-parameter edit in the same block must build one
// ordered audio-side tone even when no message-thread callback is available.
// Reflecting the older full dump later must also leave the newer edit intact.
void testOrderedSysExAffectsAudioWithoutTheMessageThread()
{
    sysex::Patch sent {};
    sent.lfoRate = 0.17f;
    sent.dcoLfo = 0.11f;
    sent.cutoff = 0.29f;
    sent.resonance = 0.41f;
    sent.attack = 0.08f;
    sent.decay = 0.37f;
    sent.sustain = 0.72f;
    sent.release = 0.26f;
    sent.range = DcoRange::Four;
    sent.saw = false;
    sent.pulse = false;
    sent.chorus = ChorusMode::Off;

    // The hardware dump is seven-bit. Build the reference from exactly the
    // bytes which will arrive, then form a packed switch edit which enables
    // pulse without disturbing the full dump's other switches.
    std::array<std::uint8_t, sysex::toneByteCount> toneBytes {};
    sysex::toneBytesFromPatch (sent, toneBytes.data());
    const auto dumpPatch = sysex::patchFromToneBytes (toneBytes.data());
    auto expected = dumpPatch;
    auto afterSwitch = dumpPatch;
    afterSwitch.pulse = true;
    const int switchParameter =
        static_cast<int> (sysex::ToneParameter::SwitchesOne);
    const int packedSwitches = sysex::parameterValue (afterSwitch, switchParameter);
    expect (sysex::applyParameter (expected, switchParameter, packedSwitches),
            "could not build the ordered SysEx reference patch");

    std::array<std::uint8_t, sysex::patchMessageBytes> patchMessage {};
    const auto patchWritten = sysex::writePatchMessage (
        sent, 0, patchMessage.data(), patchMessage.size());
    std::array<std::uint8_t, sysex::parameterMessageBytes> parameterMessage {};
    const auto parameterWritten = sysex::writeParameterMessage (
        switchParameter, packedSwitches, 0,
        parameterMessage.data(), parameterMessage.size());
    expect (patchWritten == patchMessage.size()
                && parameterWritten == parameterMessage.size(),
            "could not build the ordered SysEx messages");

    YouKnowAudioProcessor midiDriven;
    YouKnowAudioProcessor reference;
    auto wrongPatch = dumpPatch;
    wrongPatch.chorus = ChorusMode::One;
    // Give the MIDI-driven instance the dump's quantised continuous values but
    // deliberately leave chorus at another audible tone. The reference
    // starts from the quantised dump itself, before pulse is enabled. It then
    // receives only the same parameter SysEx at sample 1 below. Thus the full
    // dump at sample 0 still has to replace the MIDI-driven tone, while both
    // engines cross the startup boundary with pulse off and put pulse on the
    // same physical converter/hold chronology.
    midiDriven.applyPatch (wrongPatch);
    reference.applyPatch (dumpPatch);
    for (auto* processor : { &midiDriven, &reference })
    {
        // This prepared-tone oracle tests Direct's atomic audio-side shadow;
        // the literal incremental ROM receive path has separate coverage.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> midiBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    float differenceBeforeReflection = 0.0f;
    float differenceAfterReflection = 0.0f;
    float peak = 0.0f;

    for (int block = 0; block < 16; ++block)
    {
        juce::MidiBuffer midi, referenceMidi;
        if (block == 0)
        {
            midi.addEvent (juce::MidiMessage::createSysExMessage (
                               patchMessage.data() + 1,
                               static_cast<int> (patchWritten) - 2),
                           0);
            midi.addEvent (juce::MidiMessage::createSysExMessage (
                               parameterMessage.data() + 1,
                               static_cast<int> (parameterWritten) - 2),
                           1);
            referenceMidi.addEvent (juce::MidiMessage::createSysExMessage (
                                        parameterMessage.data() + 1,
                                        static_cast<int> (parameterWritten) - 2),
                                    1);
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 2);
            referenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 2);
        }

        midiBuffer.clear();
        referenceBuffer.clear();
        midiDriven.processBlock (midiBuffer, midi);
        reference.processBlock (referenceBuffer, referenceMidi);
        const float blockDifference =
            maximumBufferDifference (midiBuffer, referenceBuffer);
        if (block <= 5)
            differenceBeforeReflection = std::max (differenceBeforeReflection,
                                                   blockDifference);
        else
            differenceAfterReflection = std::max (differenceAfterReflection,
                                                  blockDifference);
        peak = std::max (peak, bufferPeak (referenceBuffer));

        if (block == 5)
        {
            expect (parameterValue (midiDriven, parameters::chorusI) > 0.5f
                        && parameterValue (midiDriven, parameters::pulse) < 0.5f,
                    "SysEx wrote APVTS from the audio callback");
            midiDriven.flushPendingMidiEvents();
            expect (parameterValue (midiDriven, parameters::pulse) > 0.5f,
                    "the newer one-parameter SysEx was lost during reflection");
            std::array<std::uint8_t, sysex::toneByteCount> reflected {}, wanted {};
            sysex::toneBytesFromPatch (midiDriven.currentPatch(), reflected.data());
            sysex::toneBytesFromPatch (expected, wanted.data());
            expect (reflected == wanted,
                    "reflecting the older full SysEx overwrote the newer edit");
        }
    }

    expect (peak > 0.001f, "ordered SysEx regression rendered silence");
    // A sample-zero full dump is a startup snapshot, equivalent to preparing
    // the reference from those same quantised bytes. Both paths then receive
    // the pulse edit at sample 1 and the note at sample 2, so their converter
    // and hold histories are genuinely equivalent. Omitting or delaying the
    // full dump leaves the MIDI path's audible chorus behind;
    // omitting or reordering the edit leaves pulse off. Judge the remaining
    // numerical comparison relative to the rendered signal without weakening
    // either of those much larger ordered-event failures.
    const float toneMismatchGuard = 1.0e-3f * peak;
    expect (differenceBeforeReflection < toneMismatchGuard,
            "ordered SysEx did not match its prepared audio-side reference "
                "(max difference "
                + std::to_string (differenceBeforeReflection)
                + " against peak " + std::to_string (peak) + ")");
    // After block 5 only the MIDI-driven processor reflects its deferred host
    // state. The reference deliberately leaves its identical audio-side shadow
    // pending, so continued audio equality proves that reflection did not pull
    // the MIDI path back to the older full dump. The byte-exact patch comparison
    // above remains the primary exact guard against that reversion.
    expect (differenceAfterReflection < toneMismatchGuard,
            "later host reflection reverted the ordered SysEx tone "
                "(max difference "
                + std::to_string (differenceAfterReflection)
                + " against peak " + std::to_string (peak) + ")");

    midiDriven.releaseResources();
    reference.releaseResources();
}

// Reflection can finish in the few instructions after the audio thread has
// validated its APVTS generation but before it decides whether to retire the
// MIDI tone shadow. The acknowledgement must invalidate that already-gathered
// snapshot; otherwise one block briefly reinstalls the pre-SysEx patch.
void testReflectionAckCannotRetireShadowAgainstAStaleSnapshot()
{
    sysex::Patch sent {};
    sent.range = DcoRange::Four;
    sent.saw = false;
    sent.pulse = true;
    sent.chorus = ChorusMode::Off;
    std::array<std::uint8_t, sysex::toneByteCount> tone {};
    sysex::toneBytesFromPatch (sent, tone.data());
    const auto expected = sysex::patchFromToneBytes (tone.data());

    YouKnowAudioProcessor midiDriven;
    YouKnowAudioProcessor reference;
    midiDriven.applyPatch (expected);
    setParameterValue (midiDriven, parameters::range,
                       static_cast<float> (DcoRange::Eight));
    setParameterValue (midiDriven, parameters::saw, 1.0f);
    setParameterValue (midiDriven, parameters::pulse, 0.0f);
    reference.applyPatch (expected);
    for (auto* processor : { &midiDriven, &reference })
    {
        // Keep the race oracle on Direct's sample-zero atomic tone policy.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    std::array<std::uint8_t, sysex::patchMessageBytes> raw {};
    const auto written = sysex::writePatchMessage (
        expected, 0, raw.data(), raw.size());
    juce::MidiBuffer firstMidi, firstReferenceMidi;
    firstMidi.addEvent (juce::MidiMessage::createSysExMessage (
                            raw.data() + 1, static_cast<int> (written) - 2),
                        0);
    firstMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);
    firstReferenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 1);

    juce::AudioBuffer<float> firstBuffer (2, blockSize);
    juce::AudioBuffer<float> firstReferenceBuffer (2, blockSize);
    firstBuffer.clear();
    firstReferenceBuffer.clear();
    midiDriven.processBlock (firstBuffer, firstMidi);
    reference.processBlock (firstReferenceBuffer, firstReferenceMidi);
    float difference = maximumBufferDifference (firstBuffer,
                                                 firstReferenceBuffer);

    std::atomic<bool> snapshotCaptured { false };
    std::atomic<bool> resumeAudio { false };
    midiDriven.setMidiReflectionSnapshotBarrierForTest (&snapshotCaptured,
                                                        &resumeAudio);
    juce::AudioBuffer<float> racedBuffer (2, blockSize);
    racedBuffer.clear();
    std::thread audioThread ([&]
    {
        juce::MidiBuffer empty;
        midiDriven.processBlock (racedBuffer, empty);
    });

    const double deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
    while (! snapshotCaptured.load (std::memory_order_acquire)
           && juce::Time::getMillisecondCounterHiRes() < deadline)
        std::this_thread::yield();
    const bool reachedBarrier =
        snapshotCaptured.load (std::memory_order_acquire);
    expect (reachedBarrier,
            "audio thread did not reach the MIDI reflection race barrier");
    if (reachedBarrier)
        midiDriven.flushPendingMidiEvents();
    resumeAudio.store (true, std::memory_order_release);
    audioThread.join();

    juce::AudioBuffer<float> racedReferenceBuffer (2, blockSize);
    juce::MidiBuffer emptyReference;
    racedReferenceBuffer.clear();
    reference.processBlock (racedReferenceBuffer, emptyReference);
    difference = std::max (
        difference,
        maximumBufferDifference (racedBuffer, racedReferenceBuffer));

    expect (parameterValue (midiDriven, parameters::saw) < 0.5f
                && parameterValue (midiDriven, parameters::pulse) > 0.5f,
            "race fixture did not reflect the SysEx patch");
    expect (bufferPeak (racedReferenceBuffer) > 0.001f,
            "MIDI reflection race regression rendered silence");
    expect (difference < 2.0e-5f,
            "reflection acknowledgement retired the shadow against stale APVTS "
                "(max difference " + std::to_string (difference) + ")");

    midiDriven.releaseResources();
    reference.releaseResources();
}

// A malformed or foreign message must be ignored rather than half-applied.
// A single-parameter message from the hardware moves that control and nothing
// else -- including after an edit made from somewhere else in between. An
// earlier version cached the panel on the audio thread and staged the whole
// snapshot, which quantised every untouched control to seven bits and reverted
// anything moved since the cache was taken.
void testSingleParameterSysExDoesNotDisturbAnythingElse()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    juce::AudioBuffer<float> buffer (2, blockSize);
    const auto pump = [&] (juce::MidiBuffer& midi)
    {
        buffer.clear();
        processor.processBlock (buffer, midi);
        processor.flushPendingMidiEvents();
    };

    // Deliberately off a 7-bit step, so any round trip through the tone format
    // shows up as a changed value.
    constexpr float awkward = 0.5001f;
    setParameterValue (processor, parameters::decay, awkward);
    setParameterValue (processor, parameters::chorusI, 1.0f);
    setParameterValue (processor, parameters::chorusII, 1.0f);

    // One control moves on the hardware.
    std::array<std::uint8_t, sysex::parameterMessageBytes> first {};
    auto written = sysex::writeParameterMessage (
        static_cast<int> (sysex::ToneParameter::VcfFreq), 100, 0, first.data(),
        first.size());
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::createSysExMessage (
                       first.data() + 1, static_cast<int> (written) - 2), 0);
    pump (midi);

    expect (std::abs (parameterValue (processor, parameters::cutoff) - 100.0f / 127.0f)
                < 0.01f,
            "a single-parameter message did not reach its control");
    expect (std::abs (parameterValue (processor, parameters::decay) - awkward) < 1.0e-4f,
            "a single-parameter message quantised an untouched control");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "a single-parameter message disturbed I+II");

    // Now edit something else from the UI side, then send another hardware
    // update. The second message must not resurrect the panel as it stood when
    // the first one arrived.
    setParameterValue (processor, parameters::release, 0.8123f);
    std::array<std::uint8_t, sysex::parameterMessageBytes> second {};
    written = sysex::writeParameterMessage (
        static_cast<int> (sysex::ToneParameter::VcfRes), 20, 0, second.data(),
        second.size());
    juce::MidiBuffer later;
    later.addEvent (juce::MidiMessage::createSysExMessage (
                        second.data() + 1, static_cast<int> (written) - 2), 0);
    pump (later);

    expect (std::abs (parameterValue (processor, parameters::resonance) - 20.0f / 127.0f)
                < 0.01f,
            "the second single-parameter message did not reach its control");
    expect (std::abs (parameterValue (processor, parameters::release) - 0.8123f) < 1.0e-4f,
            "a single-parameter message reverted an edit made after the previous one");
    expect (std::abs (parameterValue (processor, parameters::cutoff) - 100.0f / 127.0f)
                < 0.01f,
            "the second message undid the first");

    processor.releaseResources();
}

// A whole bank arriving in one buffer must land intact rather than overflowing
// the handoff queue.
void testAWholeBankTransferIsNotDropped()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    juce::MidiBuffer midi;
    const auto& bank = presets::factoryBank();
    for (std::size_t index = 0; index < 64; ++index)
    {
        const auto& patch = bank[index % bank.size()].patch;
        std::array<std::uint8_t, sysex::patchMessageBytes> raw {};
        const auto written = sysex::writePatchMessage (patch, 0, raw.data(), raw.size());
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           raw.data() + 1, static_cast<int> (written) - 2),
                       static_cast<int> (index) % blockSize);
    }

    juce::AudioBuffer<float> buffer (2, blockSize);
    buffer.clear();
    processor.processBlock (buffer, midi);
    processor.flushPendingMidiEvents();

    expect (processor.getMidiEventDroppedCount() == 0,
            "a whole bank delivered in one buffer overflowed the handoff queue");

    // And the panel has to end on the last dump, not on an intermediate one.
    const auto& last = bank[63 % bank.size()].patch;
    expect (std::abs (parameterValue (processor, parameters::cutoff) - last.cutoff)
                < 0.02f,
            "the panel did not end on the final dump of the transfer");

    processor.releaseResources();
}

// The fixed FIFO holds a complete hardware bank, but an offline host can put
// more than one bank's worth of changes in a block while never dispatching the
// message loop. Events beyond the FIFO still belong in sample time. Their host
// reflection may be coalesced, provided one exact final tone (and the latest
// Program Change selection) catches up once capacity returns.
void testOverflowedMidiReflectionCoalescesWithoutDroppingAudioEvents()
{
    constexpr int recalledProgram = 3; // MIDI program 2, A13.

    YouKnowAudioProcessor midiDriven;
    YouKnowAudioProcessor reference;
    auto finalPatch = midiDriven.programPatch (recalledProgram);
    finalPatch.range = DcoRange::Four;
    finalPatch.saw = false;
    finalPatch.pulse = true;

    auto baselinePatch = finalPatch;
    baselinePatch.range = DcoRange::Eight;
    baselinePatch.saw = true;
    baselinePatch.pulse = false;

    midiDriven.applyPatch (baselinePatch);
    reference.applyPatch (baselinePatch);
    for (auto* processor : { &midiDriven, &reference })
    {
        // Direct no-op prefixes share the reference's event chronology;
        // Original must spend actual DIN time receiving every prefix byte.
        setParameterValue (*processor, parameters::originalPerformance, 0.0f);
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    const int switchParameter =
        static_cast<int> (sysex::ToneParameter::SwitchesOne);
    const int baselineSwitches =
        sysex::parameterValue (baselinePatch, switchParameter);
    const int finalSwitches = sysex::parameterValue (finalPatch, switchParameter);
    std::array<std::uint8_t, sysex::parameterMessageBytes> baselineMessage {},
                                                               finalMessage {};
    const auto baselineWritten = sysex::writeParameterMessage (
        switchParameter, baselineSwitches, 0,
        baselineMessage.data(), baselineMessage.size());
    const auto finalWritten = sysex::writeParameterMessage (
        switchParameter, finalSwitches, 0,
        finalMessage.data(), finalMessage.size());
    expect (baselineWritten == baselineMessage.size()
                && finalWritten == finalMessage.size(),
            "could not build the overflow-resync SysEx fixture");

    juce::MidiBuffer midi, referenceMidi;
    // Exactly fill the granular FIFO with no-op switch writes.
    for (int event = 0; event < 64; ++event)
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           baselineMessage.data() + 1,
                           static_cast<int> (baselineWritten) - 2),
                       event);

    // Event 65 must still recall the program in DSP. The following edits make
    // that selection intentionally edited, and are themselves also beyond the
    // FIFO. A resync which called setCurrentProgram would incorrectly erase
    // them, so this covers selector and tone coalescing together.
    midi.addEvent (juce::MidiMessage::programChange (1, 2), 64);
    referenceMidi.addEvent (juce::MidiMessage::programChange (1, 2), 64);
    for (int event = 65; event < 70; ++event)
    {
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           finalMessage.data() + 1,
                           static_cast<int> (finalWritten) - 2),
                       event);
        referenceMidi.addEvent (juce::MidiMessage::createSysExMessage (
                                    finalMessage.data() + 1,
                                    static_cast<int> (finalWritten) - 2),
                                event);
    }
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 100);
    referenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 100);

    juce::AudioBuffer<float> midiBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    midiBuffer.clear();
    referenceBuffer.clear();
    midiDriven.processBlock (midiBuffer, midi);
    reference.processBlock (referenceBuffer, referenceMidi);
    float difference = maximumBufferDifference (midiBuffer, referenceBuffer);
    float peak = bufferPeak (referenceBuffer);

    expect (midiDriven.getCurrentProgram() == 0,
            "overflowed Program Change wrote the selector on the audio thread");
    expect (parameterValue (midiDriven, parameters::saw) > 0.5f
                && parameterValue (midiDriven, parameters::pulse) < 0.5f,
            "overflowed SysEx wrote APVTS on the audio thread");

    // Reflect the 64 granular events. The fixed atomic fallback must make the
    // final snapshot available immediately after that prefix: a host may stop
    // calling processBlock as soon as this offline render finishes.
    midiDriven.flushPendingMidiEvents();
    expect (midiDriven.getCurrentProgram() == recalledProgram,
            "the overflow resync lost the latest Program Change selector");
    std::array<std::uint8_t, sysex::toneByteCount> reflected {}, expected {};
    sysex::toneBytesFromPatch (midiDriven.currentPatch(), reflected.data());
    sysex::toneBytesFromPatch (finalPatch, expected.data());
    expect (reflected == expected,
            "the overflow resync did not publish the final complete tone");
    expect (midiDriven.currentProgramIsEdited(),
            "overflow resync reloaded the program and erased later SysEx edits");
    expect (midiDriven.getMidiEventDroppedCount() == 0,
            "recoverable reflection overflow was reported as a hard event drop");

    // The next audio block observes the acknowledgement and retires its shadow;
    // doing so must not move the already-sounding voice back to the queued
    // prefix which preceded the resync.
    for (int block = 0; block < 8; ++block)
    {
        juce::MidiBuffer drivenMidi, wantedMidi;
        midiBuffer.clear();
        referenceBuffer.clear();
        midiDriven.processBlock (midiBuffer, drivenMidi);
        reference.processBlock (referenceBuffer, wantedMidi);
        difference = std::max (
            difference, maximumBufferDifference (midiBuffer, referenceBuffer));
        peak = std::max (peak, bufferPeak (referenceBuffer));
    }

    expect (peak > 0.001f, "overflow-resync regression rendered silence");
    // The event-driven instance changes a continuously running DCO shortly
    // before Note On, while the reference was prepared at the final pitch.
    // Bandlimited physical restarts correctly retain a minute pre-note phase/
    // residual difference; this bound remains far below an audible or stale-
    // patch mismatch while no longer demanding an artificial hard reset.
    expect (difference < 3.0e-5f,
            "event 65+ did not reach DSP in sample order, or resync reverted it "
                "(max difference " + std::to_string (difference) + ")");

    midiDriven.releaseResources();
    reference.releaseResources();
}

// Coalescing a gap made only of single-parameter messages must retain their
// normal "this control and nothing else" semantics. A whole-shadow writeback
// would overwrite unrelated automation which happened after the audio snapshot
// but before the message thread finally drained it.
void testSingleParameterOverflowResyncPreservesLaterUnrelatedEdit()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    constexpr int parameter = static_cast<int> (sysex::ToneParameter::VcfFreq);
    constexpr int queuedValue = 11;
    constexpr int overflowValue = 103;
    std::array<std::uint8_t, sysex::parameterMessageBytes> queued {}, overflow {};
    const auto queuedWritten = sysex::writeParameterMessage (
        parameter, queuedValue, 0, queued.data(), queued.size());
    const auto overflowWritten = sysex::writeParameterMessage (
        parameter, overflowValue, 0, overflow.data(), overflow.size());

    juce::MidiBuffer midi;
    for (int event = 0; event < 64; ++event)
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           queued.data() + 1,
                           static_cast<int> (queuedWritten) - 2),
                       event);
    for (int event = 64; event < 70; ++event)
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           overflow.data() + 1,
                           static_cast<int> (overflowWritten) - 2),
                       event);

    juce::AudioBuffer<float> buffer (2, blockSize);
    buffer.clear();
    processor.processBlock (buffer, midi);

    constexpr float laterRelease = 0.8123f;
    setParameterValue (processor, parameters::release, laterRelease);
    processor.flushPendingMidiEvents();
    expect (std::abs (parameterValue (processor, parameters::cutoff)
                     - static_cast<float> (overflowValue) / 127.0f) < 1.0e-5f,
            "single-parameter overflow did not reflect its final touched value");
    expect (std::abs (parameterValue (processor, parameters::release)
                     - laterRelease) < 1.0e-5f,
            "single-parameter overflow snapshot overwrote unrelated later automation");
    expect (processor.getMidiEventDroppedCount() == 0,
            "single-parameter overflow was reported as a hard drop");

    processor.releaseResources();
}

void testStateSaveIncludesUnreflectedMidiTone()
{
    for (const bool fullDump : { false, true })
        for (const int eventCount : { 1, 70 })
        {
            YouKnowAudioProcessor source;
            source.setCurrentProgram (7);
            constexpr float volume = 0.4321f;
            setParameterValue (source, parameters::volume, volume);
            source.prepareToPlay (sampleRate, blockSize);
            const auto oldCutoff = parameterValue (source, parameters::cutoff);
            const auto wanted = source.programPatch (3);
            std::array<std::uint8_t, sysex::patchMessageBytes> dump {};
            const auto written = sysex::writePatchMessage (
                wanted, 0, dump.data(), dump.size());
            juce::MidiBuffer midi;
            for (int event = 0; event < eventCount; ++event)
                midi.addEvent (
                    fullDump ? juce::MidiMessage::createSysExMessage (
                                   dump.data() + 1, static_cast<int> (written) - 2)
                             : juce::MidiMessage::programChange (1, 2),
                    event);
            juce::AudioBuffer<float> buffer (2, blockSize);
            source.processBlock (buffer, midi);

            juce::MemoryBlock state;
            std::thread hostSave ([&] { source.getStateInformation (state); });
            hostSave.join();
            expect (source.getCurrentProgram() == 7
                        && std::abs (parameterValue (source, parameters::cutoff)
                                     - oldCutoff) < 1.0e-6f,
                    "state save consumed MIDI reflection or changed live parameters");
            YouKnowAudioProcessor restored;
            restored.setStateInformation (state.getData(),
                                          static_cast<int> (state.getSize()));
            std::array<std::uint8_t, sysex::toneByteCount> expectedTone {}, savedTone {};
            sysex::toneBytesFromPatch (wanted, expectedTone.data());
            sysex::toneBytesFromPatch (restored.currentPatch(), savedTone.data());
            expect (savedTone == expectedTone
                        && restored.getCurrentProgram() == (fullDump ? 7 : 3),
                    "immediate host save omitted queued or overflowed MIDI tone/program");
            expect (std::abs (parameterValue (restored, parameters::volume) - volume)
                        < 1.0e-5f,
                    "saving a MIDI tone replaced a live performance control");

            // A complete UI/host recall is newer than the published MIDI tone,
            // even if no audio block or message-thread reflection follows it.
            source.setCurrentProgram (9);
            source.getStateInformation (state);
            restored.setStateInformation (state.getData(),
                                          static_cast<int> (state.getSize()));
            expect (restored.getCurrentProgram() == 9
                        && ! restored.currentProgramIsEdited(),
                    "state save resurrected MIDI superseded by a later host recall");
            source.flushPendingMidiEvents();
            expect (source.getCurrentProgram() == 9 && ! source.currentProgramIsEdited(),
                    "saving MIDI changed subsequent stale-event retirement");
            source.releaseResources();
        }
}

void testStateSavePreservesEditsAfterMidiReflection()
{
    YouKnowAudioProcessor source;
    source.prepareToPlay (sampleRate, blockSize);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::programChange (1, 2), 0);
    source.processBlock (buffer, midi);

    // Hosts can edit and save synchronously from the reflected program-change
    // notification. The MIDI acknowledgement must already belong to APVTS.
    struct SaveAfterProgramNotification final : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor* processor,
                                     const ChangeDetails& details) override
        {
            if (! details.programChanged)
                return;
            auto& source = *static_cast<YouKnowAudioProcessor*> (processor);
            setParameterValue (source, parameters::release, 0.8123f);
            source.getStateInformation (state);
        }
        juce::MemoryBlock state;
    } listener;
    source.addListener (&listener);
    source.flushPendingMidiEvents();
    source.removeListener (&listener);
    expect (! listener.state.isEmpty(), "MIDI reflection sent no program notification");
    YouKnowAudioProcessor restored;
    restored.setStateInformation (listener.state.getData(),
                                  static_cast<int> (listener.state.getSize()));
    expect (std::abs (parameterValue (restored, parameters::release) - 0.8123f) < 1.0e-5f,
            "state save overlaid acknowledged MIDI onto a later host edit");

    std::array<std::uint8_t, sysex::parameterMessageBytes> message {};
    const auto written = sysex::writeParameterMessage (
        static_cast<int> (sysex::ToneParameter::VcfFreq), 17, 0,
        message.data(), message.size());
    for (int event = 0; event < 70; ++event)
        midi.addEvent (juce::MidiMessage::createSysExMessage (
                           message.data() + 1, static_cast<int> (written) - 2), event);
    source.processBlock (buffer, midi);
    setParameterValue (source, parameters::release, 0.7345f);
    juce::MemoryBlock state;
    source.getStateInformation (state);
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    expect (std::abs (parameterValue (restored, parameters::cutoff) - 17.0f / 127.0f)
                < 1.0e-5f
                && std::abs (parameterValue (restored, parameters::release) - 0.7345f)
                       < 1.0e-5f,
            "saving pending single-parameter MIDI reverted unrelated later automation");
    source.releaseResources();
}

// SysEx files and host sessions save the same currently sounding tone, even
// when MIDI reflection has not run. Neither save may consume the pending FIFO.
void testSysExExportUsesCoherentCurrentTone()
{
    for (int kind = 0; kind < 3; ++kind)
        for (const int eventCount : { 1, 70 })
        {
            YouKnowAudioProcessor processor;
            processor.setCurrentProgram (7);
            processor.setChorusModeFromUi (ChorusMode::OneTwo);
            processor.prepareToPlay (sampleRate, blockSize);
            auto wanted = kind == 2 ? processor.currentPatch() : processor.programPatch (3);
            if (kind == 0)
                wanted.chorus = ChorusMode::One;
            const auto oldCutoff = parameterValue (processor, parameters::cutoff);
            std::array<std::uint8_t, sysex::patchMessageBytes> raw {};
            const auto written = kind == 2
                ? sysex::writeParameterMessage (
                      static_cast<int> (sysex::ToneParameter::VcfFreq), 17, 0,
                      raw.data(), raw.size())
                : sysex::writePatchMessage (wanted, 0, raw.data(), raw.size());
            juce::MidiBuffer midi;
            for (int event = 0; event < eventCount; ++event)
                midi.addEvent (
                    kind == 1 ? juce::MidiMessage::programChange (1, 2)
                              : juce::MidiMessage::createSysExMessage (
                                    raw.data() + 1, static_cast<int> (written) - 2),
                    event);
            juce::AudioBuffer<float> buffer (2, blockSize);
            processor.processBlock (buffer, midi);
            if (kind == 2)
            {
                wanted.cutoff = 17.0f / 127.0f;
                wanted.release = 0.7345f;
                setParameterValue (processor, parameters::release, wanted.release);
            }

            juce::MidiMessage exported;
            bool collapsed = false;
            std::thread hostSave ([&] {
                exported = processor.currentPatchAsSysEx (5, &collapsed);
            });
            hostSave.join();
            sysex::Patch decoded {};
            int channel = -1;
            expect (sysex::readPatchMessage (
                        exported.getRawData(),
                        static_cast<std::size_t> (exported.getRawDataSize()),
                        decoded, channel) && channel == 5,
                    "pending MIDI export produced invalid SysEx or changed channel");
            std::array<std::uint8_t, sysex::toneByteCount> actual {}, expected {};
            sysex::toneBytesFromPatch (decoded, actual.data());
            sysex::toneBytesFromPatch (wanted, expected.data());
            expect (actual == expected && collapsed == (kind == 2),
                    "SysEx export lost pending tone/edits or reported stale I+II state");
            expect (processor.getCurrentProgram() == 7
                        && parameterValue (processor, parameters::cutoff) == oldCutoff,
                    "SysEx export consumed pending MIDI reflection");

            // A new message per export: JUCE 8.0.14's MidiMessage move
            // assignment overwrites a heap-held SysEx without freeing it, which
            // LeakSanitizer reports.
            processor.setCurrentProgram (9);
            const auto afterRecall = processor.currentPatchAsSysEx (0, &collapsed);
            sysex::readPatchMessage (
                afterRecall.getRawData(),
                static_cast<std::size_t> (afterRecall.getRawDataSize()), decoded, channel);
            sysex::toneBytesFromPatch (decoded, actual.data());
            sysex::toneBytesFromPatch (processor.programPatch (9), expected.data());
            expect (actual == expected && ! collapsed,
                    "SysEx export resurrected MIDI superseded by a later recall");
            processor.flushPendingMidiEvents();
            setParameterValue (processor, parameters::release, 0.8123f);
            const auto afterEdit = processor.currentPatchAsSysEx (0);
            sysex::readPatchMessage (
                afterEdit.getRawData(),
                static_cast<std::size_t> (afterEdit.getRawDataSize()), decoded, channel);
            expect (std::abs (decoded.release - 0.8123f) < 0.5f / 127.0f,
                    "SysEx export overlaid retired MIDI onto a later panel edit");
            processor.releaseResources();
        }

    struct ExportDuringRecall final : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor* processor,
                                              int, float) override
        {
            if (saved)
                return;
            saved = true;
            message = static_cast<YouKnowAudioProcessor*> (processor)
                          ->currentPatchAsSysEx (0, &collapsed);
        }
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        bool saved = false, collapsed = false;
        juce::MidiMessage message;
    } listener;
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (1);
    processor.setChorusModeFromUi (ChorusMode::OneTwo);
    const auto prior = processor.currentPatch();
    processor.addListener (&listener);
    processor.setCurrentProgram (2);
    processor.removeListener (&listener);
    sysex::Patch decoded {};
    int channel = -1;
    expect (listener.saved && listener.collapsed
                && sysex::readPatchMessage (
                    listener.message.getRawData(),
                    static_cast<std::size_t> (listener.message.getRawDataSize()),
                    decoded, channel),
            "reentrant SysEx export did not return a complete pre-recall snapshot");
    std::array<std::uint8_t, sysex::toneByteCount> actual {}, expected {};
    sysex::toneBytesFromPatch (decoded, actual.data());
    sysex::toneBytesFromPatch (prior, expected.data());
    expect (actual == expected && processor.getCurrentProgram() == 2
                && ! processor.currentProgramIsEdited(),
            "reentrant SysEx export captured a hybrid or disrupted the outer recall");
}

// A saved program index has to come back, or the host's selector and the sound
// disagree after a reload.
void testSelectedProgramSurvivesAStateRoundTrip()
{
    YouKnowAudioProcessor source;
    source.setCurrentProgram (3);
    juce::MemoryBlock state;
    source.getStateInformation (state);

    YouKnowAudioProcessor destination;
    destination.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    expect (destination.getCurrentProgram() == 3,
            "the selected program did not survive a state round trip");

    // Schema 2's indices named the former 32 custom sounds. Reusing one as a
    // historical-bank identity would preserve the audio parameters but attach
    // a false name and selector. Migration keeps the sound and clears only that
    // obsolete identity.
    const auto schema3Xml = juce::AudioProcessor::getXmlFromBinary (
        state.getData(), static_cast<int> (state.getSize()));
    expect (schema3Xml != nullptr,
            "could not decode the current program-state fixture");
    if (schema3Xml != nullptr)
    {
        auto schema2State = juce::ValueTree::fromXml (*schema3Xml);
        schema2State.setProperty ("stateSchemaVersion", 2, nullptr);
        schema2State.setProperty ("program", 17, nullptr);
        juce::MemoryBlock schema2Bytes;
        if (const auto xml = schema2State.createXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, schema2Bytes);
        else
            expect (false, "could not serialise the schema-2 program fixture");

        YouKnowAudioProcessor migrated;
        migrated.setStateInformation (
            schema2Bytes.getData(), static_cast<int> (schema2Bytes.getSize()));
        std::array<std::uint8_t, sysex::toneByteCount> before {}, after {};
        sysex::toneBytesFromPatch (source.currentPatch(), before.data());
        sysex::toneBytesFromPatch (migrated.currentPatch(), after.data());
        expect (before == after,
                "factory-bank migration changed the saved sound");
        expect (migrated.getCurrentProgram() == 0,
                "schema-2 custom program was mislabeled as a historical tone");
        expect (migrated.currentProgramIsEdited(),
                "migrated custom sound was not marked as an edited panel");
    }

    // Older chunks have no program property at all. Loading one into an
    // already-used processor must not leave the previous selector attached to
    // unrelated restored parameters.
    auto oldState = source.parameters.copyState();
    oldState.removeProperty ("program", nullptr);
    juce::MemoryBlock oldBytes;
    if (const auto xml = oldState.createXml())
        juce::AudioProcessor::copyXmlToBinary (*xml, oldBytes);
    else
        expect (false, "could not serialise a pre-program-index state");

    destination.setCurrentProgram (7);
    destination.setStateInformation (oldBytes.getData(),
                                     static_cast<int> (oldBytes.getSize()));
    expect (destination.getCurrentProgram() == 0,
            "a state with no program property retained a stale selection");
}

// Hosts are allowed to request state and issue recalls from threads other than
// the message thread. Overlapping writers must serialize, and a racing save
// must contain one complete program rather than a hybrid of two recalls.
void testConcurrentProgramRecallSavesACoherentState()
{
    YouKnowAudioProcessor source;
    source.setCurrentProgram (1);

    std::atomic<bool> start { false };
    std::atomic<int> writersFinished { 0 };
    const auto recall = [&] (int first, int second)
    {
        while (! start.load (std::memory_order_acquire))
            std::this_thread::yield();

        for (int iteration = 0; iteration < 500; ++iteration)
        {
            source.setCurrentProgram ((iteration & 1) == 0 ? first : second);
            std::this_thread::yield();
        }
        writersFinished.fetch_add (1, std::memory_order_release);
    };
    std::thread firstWriter (recall, 1, 2);
    std::thread secondWriter (recall, 3, 4);

    start.store (true, std::memory_order_release);
    int snapshots = 0;
    int snapshotsRequestedWhileRecalling = 0;
    do
    {
        if (writersFinished.load (std::memory_order_acquire) != 2)
            ++snapshotsRequestedWhileRecalling;

        juce::MemoryBlock state;
        source.getStateInformation (state);
        expect (! state.isEmpty(), "a concurrent state request returned no state");
        if (state.isEmpty())
            continue;

        YouKnowAudioProcessor restored;
        restored.setStateInformation (state.getData(),
                                      static_cast<int> (state.getSize()));
        const int program = restored.getCurrentProgram();
        expect (program >= 1 && program <= 4,
                "a concurrent save carried an impossible program index");

        std::array<std::uint8_t, sysex::toneByteCount> restoredBytes {},
                                                          programBytes {};
        sysex::toneBytesFromPatch (restored.currentPatch(), restoredBytes.data());
        sysex::toneBytesFromPatch (restored.programPatch (program),
                                   programBytes.data());
        expect (restoredBytes == programBytes,
                "a concurrent save paired a program index with a hybrid recall");
        expect (! restored.currentProgramIsEdited(),
                "a concurrent program save reopened as an edited factory patch");
        ++snapshots;
    }
    while (snapshots < 64
           || writersFinished.load (std::memory_order_acquire) != 2);

    firstWriter.join();
    secondWriter.join();
    expect (snapshotsRequestedWhileRecalling > 0,
            "the concurrent state regression did not overlap a recall request");
}

void testReentrantStateSaveReturnsThePreRecallSnapshot()
{
    YouKnowAudioProcessor source;
    source.setCurrentProgram (1);
    FirstParameterStateSaver listener;

    source.addListener (&listener);
    source.setCurrentProgram (2);
    source.removeListener (&listener);

    expect (listener.saved, "program recall notified no host listener");
    expect (! listener.state.isEmpty(),
            "a re-entrant state save returned no stable fallback");
    expect (source.getCurrentProgram() == 2 && ! source.currentProgramIsEdited(),
            "the recall did not commit completely after the re-entrant save");
    if (listener.state.isEmpty())
        return;

    YouKnowAudioProcessor restored;
    restored.setStateInformation (listener.state.getData(),
                                  static_cast<int> (listener.state.getSize()));
    expect (restored.getCurrentProgram() == 1,
            "a re-entrant save did not return the complete pre-recall program");
    expect (! restored.currentProgramIsEdited(),
            "a re-entrant save returned a hybrid program state");
}

void testForeignSysExLeavesThePatchAlone()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);
    const auto before = parameterValue (processor, parameters::cutoff);

    const std::array<std::uint8_t, 6> body { 0x43, 0x30, 0x00, 0x01, 0x02, 0x03 };
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::createSysExMessage (body.data(),
                                                          static_cast<int> (body.size())),
                   0);
    juce::AudioBuffer<float> buffer (2, blockSize);
    buffer.clear();
    processor.processBlock (buffer, midi);
    processor.flushPendingMidiEvents();

    expect (std::abs (parameterValue (processor, parameters::cutoff) - before) < 1.0e-6f,
            "a foreign sysex message moved the patch");
    processor.releaseResources();
}

// A lane automating one of the previous release's ids still has to control
// the sound. The bridge forwards a change to the pair that replaced it.
void testLegacyAutomationIdsStillReachTheSwitches()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);

    // Unison through the old three-way id.
    setParameterValue (processor, parameters::legacyKeyMode, 2.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "the legacy key mode did not reach both POLY buttons");

    setParameterValue (processor, parameters::legacyChorus, 2.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::chorusII) > 0.5f
                && parameterValue (processor, parameters::chorusI) < 0.5f,
            "the legacy chorus id did not reach the chorus buttons");

    // The bridge must not fight the panel: a direct change to a switch stands
    // until the legacy id itself moves again.
    setParameterValue (processor, parameters::chorusII, 0.0f);
    setParameterValue (processor, parameters::chorusI, 1.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "the legacy bridge overwrote a switch the player had just moved");

    // The modern pair has four valid combinations. The old three-way id cannot
    // select I+II, but neither may its timer erase a direct automation write.
    setParameterValue (processor, parameters::chorusII, 1.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "the legacy bridge collapsed automated I+II to Chorus II");

    processor.releaseResources();
}

// Ordering is based on the last actual edit, not on which compatibility path
// the 20 ms timer happens to inspect first. A modern pair edit made after an
// old-id write must win even when that old write has not yet been forwarded.
void testLaterEditorPairEditSupersedesPendingLegacyAutomation()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test pair authority without an editor");
    if (editor == nullptr)
        return;

    auto* chorusI = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "I"));
    auto* poly2 = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "POLY 2"));
    expect (chorusI != nullptr && poly2 != nullptr,
            "the editor pair-authority controls were not found");
    if (chorusI == nullptr || poly2 == nullptr)
        return;

    const auto previousModifiers = juce::ModifierKeys::currentModifiers;
    juce::ModifierKeys::currentModifiers = {};

    // Old Chorus II automation is pending; a later physical I click wins.
    setParameterValue (processor, parameters::legacyChorus, 2.0f);
    chorusI->setToggleState (true, juce::sendNotificationSync);
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "the later Chorus I click did not establish the modern pair");

    // Likewise, pending old Unison followed by an ordinary POLY 2 contact is
    // Poly 2 now, including in audio before the timer has run.
    setParameterValue (processor, parameters::legacyKeyMode, 2.0f);
    poly2->onClick();
    expect (parameterValue (processor, parameters::poly1) < 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "the later Poly 2 click did not establish the modern pair");

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
    buffer.clear();
    processor.processBlock (buffer, midi);
    renderBlocks (processor, buffer, 3);
    expect (processor.getActiveVoiceCount() == 1,
            "audio rendered pending legacy Unison over the later Poly 2 click");

    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "the timer overwrote later Chorus I with pending legacy II");
    expect (parameterValue (processor, parameters::poly1) < 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "the timer overwrote later Poly 2 with pending legacy Unison");

    juce::ModifierKeys::currentModifiers = previousModifiers;
    processor.releaseResources();
}

// A selected hardware contact is still an event when its lamp does not move.
// Consequently a repeated Poly/Unison press is newer than pending automation
// on the obsolete three-way id, just like a pair-changing press is.
void testRepeatedPolyPressSupersedesPendingLegacyAutomation()
{
    const auto previousModifiers = juce::ModifierKeys::currentModifiers;

    {
        YouKnowAudioProcessor processor;
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        auto* poly1 = editor == nullptr ? nullptr : dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, "POLY 1"));
        expect (poly1 != nullptr,
                "cannot test repeated Poly 1 authority without its editor button");
        if (poly1 != nullptr)
        {
            juce::ModifierKeys::currentModifiers = {};
            setParameterValue (processor, parameters::legacyKeyMode, 2.0f);
            poly1->onClick(); // selected lamp remains on, but the contact repeats

            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
            buffer.clear();
            processor.processBlock (buffer, midi);
            renderBlocks (processor, buffer, 3);
            expect (processor.getActiveVoiceCount() == 1,
                    "pending legacy Unison beat a later repeated Poly 1 press");

            processor.forwardLegacyModeParametersForTest();
            expect (parameterValue (processor, parameters::poly1) > 0.5f
                        && parameterValue (processor, parameters::poly2) < 0.5f,
                    "the timer overwrote a later repeated Poly 1 press");
        }
        processor.releaseResources();
    }

    {
        YouKnowAudioProcessor processor;
        processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        auto* poly1 = editor == nullptr ? nullptr : dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, "POLY 1"));
        expect (poly1 != nullptr,
                "cannot test repeated Unison authority without a POLY button");
        if (poly1 != nullptr)
        {
            juce::ModifierKeys::currentModifiers =
                juce::ModifierKeys (juce::ModifierKeys::shiftModifier);
            poly1->onClick(); // enter Unison
            setParameterValue (processor, parameters::legacyKeyMode, 1.0f);
            poly1->onClick(); // repeat the already-selected simultaneous press

            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
            buffer.clear();
            processor.processBlock (buffer, midi);
            renderBlocks (processor, buffer, 3);
            expect (processor.getActiveVoiceCount() == processor.getVoiceLimitForDisplay(),
                    "pending legacy Poly 2 beat a later repeated Unison press");

            processor.forwardLegacyModeParametersForTest();
            expect (parameterValue (processor, parameters::poly1) > 0.5f
                        && parameterValue (processor, parameters::poly2) > 0.5f,
                    "the timer overwrote a later repeated Unison press");
        }
        processor.releaseResources();
    }

    juce::ModifierKeys::currentModifiers = previousModifiers;
}

// The bridge's other half. Forwarding to the host-visible pair is the message
// thread's job, but an offline render can finish without the message loop ever
// running, so the audio thread has to resolve the legacy id itself.
void testLegacyAutomationIsHeardWithoutTheMessageThread()
{
    YouKnowAudioProcessor processor;
    processor.prepareToPlay (sampleRate, blockSize);
    juce::AudioBuffer<float> buffer (2, blockSize);

    // How many voices one note lights. Unison stacks the whole card set on it;
    // any poly mode uses one.
    const auto voicesForOneNote = [&processor, &buffer]
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        buffer.clear();
        processor.processBlock (buffer, midi);
        renderBlocks (processor, buffer, 3);
        const int voices = processor.getActiveVoiceCount();

        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::allSoundOff (1), 0);
        buffer.clear();
        processor.processBlock (buffer, off);
        renderBlocks (processor, buffer, 3);
        return voices;
    };

    expect (voicesForOneNote() == 1, "a poly patch stacked more than one voice on a note");
    expect (processor.getActiveVoiceCount() == 0, "all sound off left a voice running");

    // Deliberately no forwardLegacyModeParametersForTest() here: the point is
    // that the sound changes without it.
    setParameterValue (processor, parameters::legacyKeyMode, 2.0f);
    expect (voicesForOneNote() == processor.getVoiceLimitForDisplay(),
            "a legacy unison never reached the audio without the message thread");

    // And control goes back to the pair once it has caught up, so a direct edit
    // is not held off by a legacy id that is no longer moving.
    processor.forwardLegacyModeParametersForTest();
    setParameterValue (processor, parameters::poly2, 0.0f);
    expect (voicesForOneNote() == 1,
            "the audio bridge kept holding unison after the switches moved off it");

    processor.releaseResources();
}

// The message-thread bridge can run before the audio thread has observed the
// legacy id. A later preset recall is newer than that forwarding and must win;
// otherwise the panel shows chorus I while the engine remains stuck on II.
void testForwardedLegacyChorusDoesNotOverrideALaterPresetRecall()
{
    YouKnowAudioProcessor recalled;
    setParameterValue (recalled, parameters::legacyChorus, 2.0f);
    recalled.forwardLegacyModeParametersForTest();
    recalled.setCurrentProgram (1); // A11 stores chorus I.

    expect (parameterValue (recalled, parameters::chorusI) > 0.5f
                && parameterValue (recalled, parameters::chorusII) < 0.5f,
            "recalling a chorus-I preset did not replace forwarded chorus II");

    YouKnowAudioProcessor reference;
    reference.setCurrentProgram (1);

    // A known-wrong comparison proves the audio equality below is capable of
    // distinguishing the two clock rates, rather than merely comparing silence.
    YouKnowAudioProcessor chorusTwo;
    chorusTwo.setCurrentProgram (1);
    setParameterValue (chorusTwo, parameters::chorusI, 0.0f);
    setParameterValue (chorusTwo, parameters::chorusII, 1.0f);

    for (auto* processor : { &recalled, &reference, &chorusTwo })
    {
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> recalledBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    juce::AudioBuffer<float> chorusTwoBuffer (2, blockSize);
    float recalledDifference = 0.0f;
    float wrongModeDifference = 0.0f;
    float peak = 0.0f;

    for (int block = 0; block < 48; ++block)
    {
        juce::MidiBuffer recalledMidi, referenceMidi, chorusTwoMidi;
        if (block == 0)
        {
            const auto note = juce::MidiMessage::noteOn (1, 60, 0.8f);
            recalledMidi.addEvent (note, 0);
            referenceMidi.addEvent (note, 0);
            chorusTwoMidi.addEvent (note, 0);
        }

        recalledBuffer.clear();
        referenceBuffer.clear();
        chorusTwoBuffer.clear();
        recalled.processBlock (recalledBuffer, recalledMidi);
        reference.processBlock (referenceBuffer, referenceMidi);
        chorusTwo.processBlock (chorusTwoBuffer, chorusTwoMidi);
        recalledDifference = std::max (
            recalledDifference,
            maximumBufferDifference (recalledBuffer, referenceBuffer));
        wrongModeDifference = std::max (
            wrongModeDifference,
            maximumBufferDifference (chorusTwoBuffer, referenceBuffer));
        peak = std::max (peak, bufferPeak (referenceBuffer));
    }

    expect (peak > 0.001f, "legacy chorus regression rendered silence");
    expect (wrongModeDifference > 1.0e-5f,
            "the legacy chorus regression cannot distinguish chorus I from II");
    expect (recalledDifference < 1.0e-6f,
            "forwarded legacy chorus II overrode the later chorus-I recall in DSP");

    recalled.releaseResources();
    reference.releaseResources();
    chorusTwo.releaseResources();
}

// The inverse ordering is just as important: a host can write the old chorus
// id and then recall a patch before either the audio bridge or the 20 ms timer
// observes that write. The later patch must win both possible races.
void testPendingLegacyChorusDoesNotOverrideALaterPresetRecall()
{
    YouKnowAudioProcessor audioFirst;
    setParameterValue (audioFirst, parameters::legacyChorus, 2.0f);
    audioFirst.setCurrentProgram (1); // A11 stores chorus I.

    YouKnowAudioProcessor timerFirst;
    setParameterValue (timerFirst, parameters::legacyChorus, 2.0f);
    timerFirst.setCurrentProgram (1);
    timerFirst.forwardLegacyModeParametersForTest();
    expect (parameterValue (timerFirst, parameters::chorusI) > 0.5f
                && parameterValue (timerFirst, parameters::chorusII) < 0.5f,
            "a delayed legacy timer overwrote the later preset recall");

    YouKnowAudioProcessor reference;
    reference.setCurrentProgram (1);

    for (auto* processor : { &audioFirst, &timerFirst, &reference })
    {
        setParameterValue (*processor, parameters::calibration, 0.0f);
        setParameterValue (*processor, parameters::chorusNoise, 0.0f);
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }

    juce::AudioBuffer<float> audioFirstBuffer (2, blockSize);
    juce::AudioBuffer<float> timerFirstBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    float audioFirstDifference = 0.0f;
    float timerFirstDifference = 0.0f;
    float peak = 0.0f;

    for (int block = 0; block < 48; ++block)
    {
        juce::MidiBuffer audioFirstMidi, timerFirstMidi, referenceMidi;
        if (block == 0)
        {
            const auto note = juce::MidiMessage::noteOn (1, 60, 0.8f);
            audioFirstMidi.addEvent (note, 0);
            timerFirstMidi.addEvent (note, 0);
            referenceMidi.addEvent (note, 0);
        }

        audioFirstBuffer.clear();
        timerFirstBuffer.clear();
        referenceBuffer.clear();
        audioFirst.processBlock (audioFirstBuffer, audioFirstMidi);
        timerFirst.processBlock (timerFirstBuffer, timerFirstMidi);
        reference.processBlock (referenceBuffer, referenceMidi);
        audioFirstDifference = std::max (
            audioFirstDifference,
            maximumBufferDifference (audioFirstBuffer, referenceBuffer));
        timerFirstDifference = std::max (
            timerFirstDifference,
            maximumBufferDifference (timerFirstBuffer, referenceBuffer));
        peak = std::max (peak, bufferPeak (referenceBuffer));
    }

    expect (peak > 0.001f, "pending legacy chorus regression rendered silence");
    expect (audioFirstDifference < 1.0e-6f,
            "unseen legacy chorus II overrode the later recall in DSP");
    expect (timerFirstDifference < 1.0e-6f,
            "delayed legacy forwarding changed the recalled chorus in DSP");

    audioFirst.releaseResources();
    timerFirst.releaseResources();
    reference.releaseResources();
}

void testLegacyForwarderCanonicalisesBothPolyLampsOff()
{
    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::poly1, 0.0f);
    setParameterValue (processor, parameters::poly2, 0.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) < 0.5f,
            "direct host automation left both POLY lamps dark");

    // The repair is specific to the invalid 00 state; valid solo and unison
    // latches must remain untouched.
    setParameterValue (processor, parameters::poly1, 0.0f);
    setParameterValue (processor, parameters::poly2, 1.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::poly1) < 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "live POLY canonicalisation changed a valid Poly 2 latch");

    setParameterValue (processor, parameters::poly1, 1.0f);
    processor.forwardLegacyModeParametersForTest();
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "live POLY canonicalisation changed a valid Unison latch");
}

// A restore rewrites the legacy ids and the pairs together. Reading the
// restored legacy value as a fresh edit would forward it over the pair the
// session actually saved -- and the old three-way ids cannot even say what the
// pairs can, so the settings it destroys are exactly the new ones.
void testRestoringASessionDoesNotOverwriteItsOwnModeSwitches()
{
    YouKnowAudioProcessor source;
    // Reach Unison and Chorus II through the legacy ids, then select I+II
    // through the complete modern pair. The old chorus choice cannot name that
    // mode, so the saved pair must remain authoritative after restore.
    setParameterValue (source, parameters::legacyKeyMode, 2.0f);
    setParameterValue (source, parameters::legacyChorus, 2.0f);
    source.forwardLegacyModeParametersForTest();
    setParameterValue (source, parameters::chorusI, 1.0f);

    juce::MemoryBlock state;
    source.getStateInformation (state);

    YouKnowAudioProcessor restored;
    restored.prepareToPlay (sampleRate, blockSize);
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    restored.forwardLegacyModeParametersForTest();

    expect (parameterValue (restored, parameters::chorusI) > 0.5f
                && parameterValue (restored, parameters::chorusII) > 0.5f,
            "restoring a session collapsed I+II to Chorus II");
    expect (parameterValue (restored, parameters::poly1) > 0.5f
                && parameterValue (restored, parameters::poly2) > 0.5f,
            "the first tick after a restore put the assign mode back to the legacy id");

    // The audio thread keeps its own baseline, so it needs reseeding too.
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
    buffer.clear();
    restored.processBlock (buffer, midi);
    renderBlocks (restored, buffer, 3);
    expect (restored.getActiveVoiceCount() == restored.getVoiceLimitForDisplay(),
            "the restored session rendered the legacy assign mode, not its own");

    restored.releaseResources();
}

// A full state restore is authoritative for both split mode pairs. Legacy host
// writes queued immediately before it must not leak through later merely because
// neither the audio bridge nor the message-thread timer saw them first.
void testPendingLegacyModesDoNotOverrideALaterStateRestore()
{
    YouKnowAudioProcessor source;
    setParameterValue (source, parameters::poly1, 0.0f);
    setParameterValue (source, parameters::poly2, 1.0f); // saved Poly 2
    setParameterValue (source, parameters::chorusI, 1.0f);
    setParameterValue (source, parameters::chorusII, 0.0f);
    setParameterValue (source, parameters::calibration, 0.0f);
    setParameterValue (source, parameters::chorusNoise, 0.0f);
    juce::MemoryBlock state;
    source.getStateInformation (state);

    YouKnowAudioProcessor timerFirst;
    setParameterValue (timerFirst, parameters::legacyKeyMode, 2.0f);
    setParameterValue (timerFirst, parameters::legacyChorus, 2.0f);
    timerFirst.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    timerFirst.forwardLegacyModeParametersForTest();
    expect (parameterValue (timerFirst, parameters::poly1) < 0.5f
                && parameterValue (timerFirst, parameters::poly2) > 0.5f,
            "a delayed legacy key-mode timer overwrote the later state restore");
    expect (parameterValue (timerFirst, parameters::chorusI) > 0.5f
                && parameterValue (timerFirst, parameters::chorusII) < 0.5f,
            "a delayed legacy chorus timer overwrote the later state restore");

    YouKnowAudioProcessor audioFirst;
    YouKnowAudioProcessor reference;
    for (auto* processor : { &audioFirst, &reference })
    {
        processor->setPlayConfigDetails (0, 2, sampleRate, blockSize);
        processor->prepareToPlay (sampleRate, blockSize);
    }
    setParameterValue (audioFirst, parameters::legacyKeyMode, 2.0f);
    setParameterValue (audioFirst, parameters::legacyChorus, 2.0f);
    audioFirst.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    reference.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    juce::AudioBuffer<float> audioFirstBuffer (2, blockSize);
    juce::AudioBuffer<float> referenceBuffer (2, blockSize);
    float difference = 0.0f;
    float peak = 0.0f;
    for (int block = 0; block < 48; ++block)
    {
        juce::MidiBuffer audioFirstMidi, referenceMidi;
        if (block == 0)
        {
            const auto note = juce::MidiMessage::noteOn (1, 60, 0.8f);
            audioFirstMidi.addEvent (note, 0);
            referenceMidi.addEvent (note, 0);
        }
        audioFirstBuffer.clear();
        referenceBuffer.clear();
        audioFirst.processBlock (audioFirstBuffer, audioFirstMidi);
        reference.processBlock (referenceBuffer, referenceMidi);
        difference = std::max (
            difference, maximumBufferDifference (audioFirstBuffer, referenceBuffer));
        peak = std::max (peak, bufferPeak (referenceBuffer));
    }

    expect (peak > 0.001f, "pending legacy state-restore regression rendered silence");
    expect (difference < 1.0e-6f,
            "unseen legacy mode writes changed the later restored state in DSP");
    expect (audioFirst.getActiveVoiceCount() == 1,
            "pending legacy Unison survived a later Poly 2 state restore");

    audioFirst.releaseResources();
    reference.releaseResources();
}

// A host may restore its state, write the first automation point and only then
// ask for the first audio block. Reseeding the compatibility bridge from the
// live parameter at block time would mistake that automation for the restored
// baseline and swallow it.
void testLegacyAutomationBetweenRestoreAndFirstBlockIsHonoured()
{
    YouKnowAudioProcessor source;
    setParameterValue (source, parameters::legacyKeyMode, 0.0f);
    setParameterValue (source, parameters::poly1, 1.0f);
    setParameterValue (source, parameters::poly2, 0.0f);
    juce::MemoryBlock state;
    source.getStateInformation (state);

    YouKnowAudioProcessor restored;
    restored.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    restored.prepareToPlay (sampleRate, blockSize);
    restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    // Deliberately do not run the message-thread forwarding helper. This is an
    // automation write after restore and the audio thread must hear it itself.
    setParameterValue (restored, parameters::legacyKeyMode, 2.0f);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
    buffer.clear();
    restored.processBlock (buffer, midi);
    renderBlocks (restored, buffer, 3);

    expect (restored.getActiveVoiceCount() == restored.getVoiceLimitForDisplay(),
            "legacy automation between restore and first audio was swallowed");
    restored.releaseResources();
}

// The product program bar recalls a complete plug-in state. Its EDITED lamp
// therefore follows both the JUNO tone-memory bytes and the surrounding
// performance/model controls which a host program also restores.
void testEditedFlagFollowsTheCompleteProgram()
{
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (3);
    expect (! processor.currentProgramIsEdited(),
            "a freshly recalled patch already claims to be edited");

    setParameterValue (processor, parameters::volume, 0.42f);
    expect (processor.currentProgramIsEdited(),
            "moving product-program volume did not count as an edit");

    processor.setCurrentProgram (3);
    expect (! processor.currentProgramIsEdited(),
            "reloading the program did not restore its volume");

    setParameterValue (processor, parameters::cutoff, 0.137f);
    expect (processor.currentProgramIsEdited(),
            "moving the cutoff away from the recalled patch went unnoticed");

    // Recalling the same program again is how the edits are thrown away.
    processor.setCurrentProgram (3);
    expect (! processor.currentProgramIsEdited(),
            "reloading the program did not restore it");

    // INIT is a program like any other, and every factory patch has to be
    // reachable without the bar reporting an edit that was never made.
    for (int index = 0; index < processor.getNumPrograms(); ++index)
    {
        processor.setCurrentProgram (index);
        expect (! processor.currentProgramIsEdited(),
                std::string ("program ") + std::to_string (index)
                    + " does not survive being recalled");
    }

    // Each visible parameter must independently light EDITED. Poisoning the
    // entire state at once would let one checked field conceal another that
    // had accidentally been omitted from the comparison.
    for (const auto& expected : expectedParameters)
    {
        if (std::strcmp (expected.id, parameters::legacyKeyMode) == 0
            || std::strcmp (expected.id, parameters::legacyChorus) == 0
            || std::strcmp (expected.id, parameters::legacyHq) == 0
            || std::strcmp (expected.id, parameters::quality) == 0
            || std::strcmp (expected.id, parameters::vcfTanhMode) == 0
            || std::strcmp (expected.id, parameters::vcfFastEarlyMode) == 0
            || std::strcmp (expected.id, parameters::vcfSolverMode) == 0
            // Aging is not part of a preset, so it cannot mark one as edited.
            || std::strcmp (expected.id, parameters::aging) == 0
            || std::strcmp (expected.id, parameters::pitchBend) == 0
            || std::strcmp (expected.id, parameters::modulation) == 0
            || std::strcmp (expected.id, parameters::outputSelector) == 0
            || std::strcmp (expected.id, parameters::outputLoad) == 0
            || std::strcmp (expected.id, parameters::originalPerformance) == 0
            || std::strcmp (expected.id, parameters::outputCapacitance) == 0
            || std::strcmp (expected.id, parameters::outputRoute) == 0
            || std::strcmp (expected.id, parameters::headphoneLoad) == 0)
            continue;

        processor.setCurrentProgram (0);
        auto* parameter = processor.parameters.getParameter (expected.id);
        expect (parameter != nullptr,
                std::string ("cannot edit program parameter ") + expected.id);
        if (parameter == nullptr)
            continue;
        const float edit = parameter->getValue() < 0.5f ? 0.87f : 0.13f;
        parameter->setValueNotifyingHost (edit);
        expect (processor.currentProgramIsEdited(),
                std::string ("EDITED ignored parameter ") + expected.id);
    }
}

void testFactoryProgramsLoad()
{
    YouKnowAudioProcessor processor;
    // Program 0 is the init patch, so the bank sits at 1..N.
    expect (processor.getNumPrograms()
                == presets::presetCount + presets::productPresetCount + 1,
            "the host does not see the factory and original product banks");
    expect (processor.getProgramName (0) == "INIT",
            "program 0 is not the init patch");
    // A freshly constructed processor holds the layout defaults, so the program
    // it reports has to be the one that actually describes them.
    expect (processor.getCurrentProgram() == 0,
            "a new processor claims a factory program it has not loaded");
    expect (processor.programPatch (0).attack == 0.0f
                && parameterValue (processor, parameters::attack) == 0.0f,
            "INIT still hides a non-zero attack behind the bottom slider step");

    for (int index = 0; index < processor.getNumPrograms(); ++index)
        expect (processor.getProgramName (index).isNotEmpty(),
                "a factory program has no name");
    expect (processor.getProgramName (-1).isEmpty(),
            "a negative program index returned a name");
    expect (processor.getProgramName (processor.getNumPrograms()).isEmpty(),
            "a program index past the end returned a name");

    const auto& bank = presets::factoryBank();
    expect (bank[13].controls.transpose == 12
                && bank[16].controls.transpose == 12
                && bank[58].controls.transpose == -12,
            "archival octave-playing directions are missing");
    expect (bank[31].controls.keyMode == KeyMode::Unison
                && bank[43].controls.keyMode == KeyMode::Unison
                && bank[44].controls.keyMode == KeyMode::Unison
                && bank[45].controls.keyMode == KeyMode::Unison,
            "archival unison-playing directions are missing");

    processor.setCurrentProgram (32); // A48 Synth Bass I (unison)
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "a product recall did not apply the factory sound's unison direction");
    processor.setCurrentProgram (14); // A26 Celeste, one octave up
    expect (std::abs (parameterValue (processor, parameters::transpose) - 12.0f)
                < 1.0e-4f,
            "a product recall did not apply the factory sound's octave direction");

    // The host/program-bar abstraction is a complete product preset, so it
    // restores the plug-in controls around the hardware-format tone too.
    setParameterValue (processor, parameters::volume, 0.42f);
    setParameterValue (processor, parameters::portamento, 0.33f);
    processor.setCurrentProgram (2);
    expect (processor.getCurrentProgram() == 2, "the selected program was not kept");

    const auto& expected = presets::factoryBank()[1].patch;
    expect (std::abs (parameterValue (processor, parameters::cutoff) - expected.cutoff)
                < 0.01f,
            "selecting a program did not load its cutoff");
    const auto& expectedControls = presets::factoryBank()[1].controls;
    expect (std::abs (parameterValue (processor, parameters::volume)
                     - expectedControls.volume) < 1.0e-4f,
            "loading a product program did not restore volume");
    expect (std::abs (parameterValue (processor, parameters::portamento)
                     - expectedControls.portamento) < 1.0e-4f,
            "loading a product program did not restore portamento");

    // INIT is the complete default product state, not only an empty hardware
    // tone. It must clear edits to extension and performance controls too.
    setParameterValue (processor, parameters::volume, 0.42f);
    setParameterValue (processor, parameters::transpose, 5.0f);
    setParameterValue (processor, parameters::attack, 0.75f);
    processor.setCurrentProgram (0);
    const presets::Preset::Controls initControls {};
    expect (std::abs (parameterValue (processor, parameters::volume)
                     - initControls.volume) < 1.0e-4f,
            "selecting INIT did not restore volume");
    expect (std::abs (parameterValue (processor, parameters::transpose)
                     - static_cast<float> (initControls.transpose)) < 1.0e-4f,
            "selecting INIT did not restore transpose");
    expect (std::abs (parameterValue (processor, parameters::cutoff) - 0.62f) < 0.01f,
            "selecting INIT did not restore the default patch");
    expect (parameterValue (processor, parameters::attack) == 0.0f,
            "selecting INIT did not restore the true minimum attack");
    processor.setCurrentProgram (2);

    processor.setCurrentProgram (-1);
    expect (processor.getCurrentProgram() == 2,
            "an out-of-range program index changed the selection");
    processor.setCurrentProgram (processor.getNumPrograms());
    expect (processor.getCurrentProgram() == 2,
            "a program index past the end changed the selection");

    // The factory bank contains only the three chorus states its tone memory
    // can store. Live I+II remains a valid panel state, but no factory entry can
    // carry it through the 18-byte patch format.
    for (int index = 1; index < processor.getNumPrograms(); ++index)
    {
        expect (presets::programPreset (index)->exportsLosslessly(),
                "a factory preset does not survive patch memory");
        expect (! processor.getProgramName (index).contains ("I+II"),
                "a factory preset advertises an unstorable I+II chorus mode");
    }
}

void testOriginalProductProgramsPreserveFactorySlotsAndState()
{
    using Category = presets::Preset::Category;
    YouKnowAudioProcessor processor;
    std::set<std::array<std::uint8_t, sysex::toneByteCount>> tones;
    for (int index = 0; index < presets::presetCount; ++index)
    {
        const auto* preset = presets::programPreset (index + 1);
        expect (preset == &presets::factoryBank()[static_cast<std::size_t> (index)],
                "original collection displaced an archival factory slot");
        std::array<std::uint8_t, sysex::toneByteCount> bytes {};
        sysex::toneBytesFromPatch (preset->patch, bytes.data());
        tones.insert (bytes);
    }
    expect (presets::programPreset (0) == nullptr
                && presets::programPreset (-1) == nullptr
                && presets::programPreset (processor.getNumPrograms()) == nullptr,
            "preset lookup accepted INIT or an invalid bank index");

    for (int index = 0; index < presets::productPresetCount; ++index)
    {
        const int program = presets::presetCount + index + 1;
        const auto& preset = presets::productBank()[static_cast<std::size_t> (index)];
        expect (presets::programPreset (program) == &preset
                    && presets::findByNumber (preset.number) == &preset,
                "original program cannot be found by its stable index or number");
        expect (preset.category == (index < 8 ? Category::Bass : Category::Pad),
                "original collection lost its eight basses/eight pads partition");
        std::array<std::uint8_t, sysex::toneByteCount> bytes {};
        sysex::toneBytesFromPatch (preset.patch, bytes.data());
        expect (tones.insert (bytes).second,
                "an original program duplicates another bank's tone bytes");
        processor.setCurrentProgram (program);
        expect (! processor.currentProgramIsEdited(),
                "an original program was marked edited immediately after recall");
        juce::MemoryBlock state;
        processor.getStateInformation (state);
        YouKnowAudioProcessor restored;
        restored.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
        expect (restored.getCurrentProgram() == program
                    && ! restored.currentProgramIsEdited(),
                "an appended original program did not survive a session round trip");
    }

    processor.prepareToPlay (sampleRate, blockSize);
    juce::AudioBuffer<float> zero (2, 0);
    for (const int midiProgram : { 0, 127 })
    {
        processor.setCurrentProgram (processor.getNumPrograms() - 1);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::programChange (1, midiProgram), 0);
        processor.processBlock (zero, midi);
        processor.flushPendingMidiEvents();
        expect (processor.getCurrentProgram() == midiProgram + 1,
                "the original collection changed hardware MIDI bank addressing");
    }
}

void testProductBassVoiceCountsInBothPlaybackModes()
{
    for (int original : { 0, 1 })
        for (const auto& preset : presets::productBank())
        {
            if (preset.controls.keyMode != KeyMode::Unison)
                continue;
            auto processor = std::make_unique<YouKnowAudioProcessor>();
            setParameterValue (*processor, parameters::originalPerformance,
                               static_cast<float> (original));
            for (int program = 1; program < processor->getNumPrograms(); ++program)
                if (presets::programPreset (program) == &preset)
                    processor->setCurrentProgram (program);
            processor->prepareToPlay (sampleRate, blockSize);
            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 48, 1.0f), 0);
            processor->processBlock (buffer, midi);
            renderBlocks (*processor, buffer, 24);
            const auto label = std::string (preset.number)
                + (original ? " Original" : " Direct");
            expect (processor->getVoiceLimitForDisplay() == preset.controls.polyphony,
                    label + " displays the wrong voice count");
            expect (processor->getActiveVoiceCount() == preset.controls.polyphony,
                    label + " does not honor its authored Unison voice count");
            expect (parameterValue (*processor, parameters::originalPerformance) == original,
                    label + " changed the session playback mode on recall");
            processor->releaseResources();
        }
}

void testOutputTrimRecallsAndPreservesSavedLevels()
{
    YouKnowAudioProcessor processor;
    for (int program = 0; program < processor.getNumPrograms(); ++program)
    {
        setParameterValue (processor, parameters::outputTrimDb, -17.25f);
        processor.setCurrentProgram (program);
        const auto* preset = presets::programPreset (program);
        const float expected = preset != nullptr ? preset->controls.outputTrimDb : 0.0f;
        expect (std::abs (parameterValue (processor, parameters::outputTrimDb) - expected)
                    < 1.0e-5f,
                "program " + std::to_string (program) + " did not recall its output trim");
        expect (! processor.currentProgramIsEdited(),
                "a recalled output trim incorrectly marks its preset edited");
    }

    // A saved edit is authoritative, even if the bank's calibration changes.
    processor.setCurrentProgram (1);
    setParameterValue (processor, parameters::outputTrimDb, 7.25f);
    juce::MemoryBlock saved;
    processor.getStateInformation (saved);
    YouKnowAudioProcessor restored;
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    expect (restored.getCurrentProgram() == 1
                && std::abs (parameterValue (restored, parameters::outputTrimDb) - 7.25f)
                       < 1.0e-5f
                && restored.currentProgramIsEdited(),
            "session restore replaced a saved output-trim edit with the bank calibration");

    // Older chunks contain all the physical controls, but no digital trim.
    // Reopen one over a boosted preset to catch stale APVTS values as well as
    // accidental use of its retained program index to choose a new gain.
    const auto xml = juce::AudioProcessor::getXmlFromBinary (
        saved.getData(), static_cast<int> (saved.getSize()));
    expect (xml != nullptr, "cannot decode output-trim migration fixture");
    if (xml == nullptr)
        return;
    auto legacy = juce::ValueTree::fromXml (*xml);
    for (int child = legacy.getNumChildren(); --child >= 0;)
        if (legacy.getChild (child).getProperty ("id").toString()
                == parameters::outputTrimDb)
            legacy.removeChild (child, nullptr);
    const auto legacyXml = legacy.createXml();
    juce::MemoryBlock legacyBytes;
    juce::AudioProcessor::copyXmlToBinary (*legacyXml, legacyBytes);
    restored.setCurrentProgram (32);
    setParameterValue (restored, parameters::outputTrimDb, 18.0f);
    restored.setStateInformation (legacyBytes.getData(),
                                  static_cast<int> (legacyBytes.getSize()));
    expect (restored.getCurrentProgram() == 1
                && parameterValue (restored, parameters::outputTrimDb) == 0.0f
                && std::abs (parameterValue (restored, parameters::volume)
                             - parameterValue (processor, parameters::volume)) < 1.0e-6f,
            "a legacy session adopted new factory loudness or retained the previous trim");
}

void testOutputTrimReachesHostAudio()
{
    auto reference = std::make_unique<YouKnowAudioProcessor>();
    auto trimmed = std::make_unique<YouKnowAudioProcessor>();
    constexpr float trimDb = -6.0f;
    setParameterValue (*trimmed, parameters::outputTrimDb, trimDb);
    reference->prepareToPlay (sampleRate, blockSize);
    trimmed->prepareToPlay (sampleRate, blockSize);
    juce::AudioBuffer<float> referenceAudio (2, blockSize), trimmedAudio (2, blockSize);
    const float gain = std::pow (10.0f, trimDb / 20.0f);
    double referenceEnergy = 0.0, errorEnergy = 0.0;
    for (int block = 0; block < 48; ++block)
    {
        juce::MidiBuffer referenceMidi, trimmedMidi;
        if (block == 0)
        {
            referenceMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
            trimmedMidi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        }
        reference->processBlock (referenceAudio, referenceMidi);
        trimmed->processBlock (trimmedAudio, trimmedMidi);
        if (block < 40)
            continue; // permit the output control's short click-free ramp
        for (int channel = 0; channel < 2; ++channel)
            for (int frame = 0; frame < blockSize; ++frame)
            {
                const double expected = referenceAudio.getSample (channel, frame) * gain;
                const double error = trimmedAudio.getSample (channel, frame) - expected;
                referenceEnergy += expected * expected;
                errorEnergy += error * error;
            }
    }
    expect (referenceEnergy > 1.0e-8 && errorEnergy < referenceEnergy * 1.0e-8,
            "Output Trim did not reach host audio as a transparent final gain");
}

void testHardwareProgrammerAddressesCompleteFactoryBank()
{
    static_assert (presets::presetCount == 2 * 8 * 8);

    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr,
            "cannot audit the hardware programmer without an editor");
    if (editor == nullptr)
        return;

    auto* selector = dynamic_cast<juce::ComboBox*> (
        findDescendantNamed (*editor, "Patch selector"));
    expect (selector != nullptr
                && selector->getNumItems() == processor.getNumPrograms(),
            "the preset menu does not contain every program exactly once");
    if (selector != nullptr)
    {
        std::vector<bool> present (static_cast<std::size_t> (processor.getNumPrograms()));
        for (int item = 0; item < selector->getNumItems(); ++item)
        {
            const int program = selector->getItemId (item) - 1;
            expect (program >= 0 && program < processor.getNumPrograms(),
                    "the sound-family menu has an invalid program ID");
            if (program < 0 || program >= processor.getNumPrograms())
                continue;
            expect (! present[static_cast<std::size_t> (program)],
                    "the sound-family menu lists a program twice");
            present[static_cast<std::size_t> (program)] = true;
            expect (selector->getItemText (item) == processor.getProgramName (program),
                    "the sound-family menu changed a saved program's identity");
        }
        for (const auto* name : { "Basses", "Brass", "Strings", "Pads" })
        {
            int sounds = 0;
            for (juce::PopupMenu::MenuItemIterator item (*selector->getRootMenu()); item.next();)
                if (item.getItem().text == name && item.getItem().subMenu != nullptr)
                    sounds = item.getItem().subMenu->getNumItems();
            expect (sounds >= 8, std::string (name) + " has too few choices in its menu");
        }
    }

    std::array<juce::Button*, 2> groups {};
    std::array<juce::Button*, 8> banks {};
    std::array<juce::Button*, 8> patches {};
    bool complete = true;
    for (int group = 0; group < 2; ++group)
    {
        const auto name = juce::String ("Group ")
                        + juce::String::charToString (
                            static_cast<juce::juce_wchar> ('A' + group));
        groups[static_cast<std::size_t> (group)] =
            dynamic_cast<juce::Button*> (findDescendantNamed (*editor, name));
        complete = complete && groups[static_cast<std::size_t> (group)] != nullptr;
    }
    for (int number = 0; number < 8; ++number)
    {
        banks[static_cast<std::size_t> (number)] = dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, "Bank " + juce::String (number + 1)));
        patches[static_cast<std::size_t> (number)] = dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, "Patch " + juce::String (number + 1)));
        complete = complete && banks[static_cast<std::size_t> (number)] != nullptr
                            && patches[static_cast<std::size_t> (number)] != nullptr;
    }
    expect (complete, "the A/B, BANK or PATCH hardware key grid is incomplete");
    if (! complete)
        return;

    for (int group = 0; group < 2; ++group)
        for (int bank = 0; bank < 8; ++bank)
            for (int patch = 0; patch < 8; ++patch)
            {
                groups[static_cast<std::size_t> (group)]->onClick();
                banks[static_cast<std::size_t> (bank)]->onClick();
                patches[static_cast<std::size_t> (patch)]->onClick();

                const int expectedProgram = 1 + group * 64 + bank * 8 + patch;
                const juce::String expectedNumber =
                    juce::String::charToString (
                        static_cast<juce::juce_wchar> ('A' + group))
                    + juce::String (bank + 1) + juce::String (patch + 1);
                expect (processor.getCurrentProgram() == expectedProgram,
                        "a hardware key combination addressed the wrong program");
                expect (processor.getProgramName (expectedProgram)
                            .startsWith (expectedNumber + " "),
                        "a hardware key combination addressed the wrong factory slot");
            }

    if (selector != nullptr)
    {
        selector->setSelectedId (processor.getNumPrograms(), juce::sendNotificationSync);
        expect (processor.getCurrentProgram() == processor.getNumPrograms() - 1,
                "the categorized menu cannot recall the final product preset");
        for (auto* group : groups)
            expect (! group->getToggleState(),
                    "a product preset incorrectly lights a hardware memory group");
        groups[0]->onClick();
        expect (processor.getCurrentProgram() == 64,
                "returning from a product preset lost the last hardware bank and patch");
    }
}

void testDerivedOriginalPanelSwitchesDriveTheirExistingParameters()
{
    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::chorusI, 1.0f);
    setParameterValue (processor, parameters::chorusII, 0.0f);
    setParameterValue (processor, parameters::portamento, 0.46f);
    setParameterValue (processor, parameters::transpose, 12.0f);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr,
            "cannot audit derived hardware switches without an editor");
    if (editor == nullptr)
        return;

    auto* chorusOff = findDescendantButtonWithText (*editor, "OFF");
    auto* portamento = dynamic_cast<juce::Slider*> (
        findDescendantNamed (*editor, "PORTA"));
    auto* portamentoSwitch = findDescendantNamed (*editor, "Portamento switch");
    auto* keyTranspose = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "Key transpose"));
    expect (chorusOff != nullptr && portamento != nullptr && keyTranspose != nullptr,
            "an original panel control is missing from the editor");
    expect (portamentoSwitch == nullptr,
            "the redundant PORTA enable switch is still in the editor");
    if (chorusOff == nullptr || portamento == nullptr || keyTranspose == nullptr)
        return;

    expect (keyTranspose->getButtonText() == "TRANSPOSE",
            "the transpose key still carries the redundant KEY prefix");
    chorusOff->onClick();
    expect (parameterValue (processor, parameters::chorusI) < 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "CHORUS OFF did not release both chorus contacts");

    portamento->setValue (0.0, juce::sendNotificationSync);
    expect (parameterValue (processor, parameters::portamento) < 1.0e-5f,
            "zero PORTA did not disable glide");
    portamento->setValue (0.46, juce::sendNotificationSync);
    expect (std::abs (parameterValue (processor, parameters::portamento) - 0.46f)
                < 1.0e-4f,
            "non-zero PORTA did not enable glide at the selected time");

    keyTranspose->onClick();
    expect (std::abs (parameterValue (processor, parameters::transpose)) < 0.5f,
            "TRANSPOSE did not switch the selected interval off");
    keyTranspose->onClick();
    expect (std::abs (parameterValue (processor, parameters::transpose) - 12.0f)
                < 0.5f,
            "TRANSPOSE did not restore the selected interval");
}

// Numerical engine policy, the inert historical HQ anchor, and Aging are not
// stored in or restored by a program: the engine settings are session
// choices, and Aging describes the instrument -- loading a program does not
// service or age the unit.
bool isProgramParameter (const char* id)
{
    return std::strcmp (id, parameters::quality) != 0
        && std::strcmp (id, parameters::vcfTanhMode) != 0
        && std::strcmp (id, parameters::vcfFastEarlyMode) != 0
        && std::strcmp (id, parameters::vcfSolverMode) != 0
        && std::strcmp (id, parameters::legacyHq) != 0
        && std::strcmp (id, parameters::aging) != 0
        && std::strcmp (id, parameters::pitchBend) != 0
        && std::strcmp (id, parameters::modulation) != 0
        && std::strcmp (id, parameters::outputSelector) != 0
        && std::strcmp (id, parameters::outputLoad) != 0
        && std::strcmp (id, parameters::originalPerformance) != 0
        && std::strcmp (id, parameters::outputCapacitance) != 0
        && std::strcmp (id, parameters::outputRoute) != 0
        && std::strcmp (id, parameters::headphoneLoad) != 0;
}

void testEveryProductProgramRestoresEveryParameter()
{
    YouKnowAudioProcessor processor;

    for (int program = 0; program < processor.getNumPrograms(); ++program)
    {
        processor.setCurrentProgram (program);
        std::array<float, expectedParameters.size()> recalledValues {};
        for (std::size_t index = 0; index < expectedParameters.size(); ++index)
            recalledValues[index] = parameterValue (
                processor, expectedParameters[index].id);

        // Move every APVTS value to the opposite side of its normalised range.
        // This includes the hidden compatibility choices, so a recall cannot
        // leave stale state behind the two physical button pairs either.
        for (const auto& expected : expectedParameters)
        {
            auto* parameter = processor.parameters.getParameter (expected.id);
            expect (parameter != nullptr,
                    std::string ("cannot poison program parameter ") + expected.id);
            if (parameter == nullptr)
                continue;
            const float poison = parameter->getValue() < 0.5f ? 0.87f : 0.13f;
            parameter->setValueNotifyingHost (poison);
        }
        const float poisonedQuality =
            parameterValue (processor, parameters::quality);
        const float poisonedLegacyHq =
            parameterValue (processor, parameters::legacyHq);
        const float poisonedAging =
            parameterValue (processor, parameters::aging);
        const float poisonedBend =
            parameterValue (processor, parameters::pitchBend);
        const float poisonedModulation =
            parameterValue (processor, parameters::modulation);
        const float poisonedVcfTanh =
            parameterValue (processor, parameters::vcfTanhMode);
        const float poisonedVcfFastEarly =
            parameterValue (processor, parameters::vcfFastEarlyMode);
        const float poisonedVcfSolver =
            parameterValue (processor, parameters::vcfSolverMode);
        const float poisonedOutputSelector = parameterValue (processor, parameters::outputSelector);
        const float poisonedOutputLoad = parameterValue (processor, parameters::outputLoad);
        const float poisonedOriginalTiming = parameterValue (processor, parameters::originalPerformance);
        const float poisonedOutputCapacitance = parameterValue (processor, parameters::outputCapacitance);
        const float poisonedOutputRoute = parameterValue (processor, parameters::outputRoute);
        const float poisonedHeadphoneLoad = parameterValue (processor, parameters::headphoneLoad);

        expect (processor.currentProgramIsEdited(),
                std::string ("program ") + std::to_string (program)
                    + " ignored edits to its complete state");
        processor.setCurrentProgram (program);

        for (std::size_t index = 0; index < expectedParameters.size(); ++index)
        {
            const auto& expected = expectedParameters[index];
            if (! isProgramParameter (expected.id))
            {
                // The opposite contract: a recall must leave the poisoned
                // engine-policy selection -- and the instrument's age --
                // exactly where the player put them.
                float retained = poisonedLegacyHq;
                if (std::strcmp (expected.id, parameters::quality) == 0)
                    retained = poisonedQuality;
                else if (std::strcmp (
                             expected.id, parameters::vcfTanhMode) == 0)
                    retained = poisonedVcfTanh;
                else if (std::strcmp (
                             expected.id, parameters::vcfFastEarlyMode) == 0)
                    retained = poisonedVcfFastEarly;
                else if (std::strcmp (
                             expected.id, parameters::vcfSolverMode) == 0)
                    retained = poisonedVcfSolver;
                else if (std::strcmp (expected.id, parameters::aging) == 0)
                    retained = poisonedAging;
                else if (std::strcmp (expected.id, parameters::pitchBend) == 0)
                    retained = poisonedBend;
                else if (std::strcmp (expected.id, parameters::modulation) == 0)
                    retained = poisonedModulation;
                else if (std::strcmp (expected.id, parameters::outputSelector) == 0)
                    retained = poisonedOutputSelector;
                else if (std::strcmp (expected.id, parameters::outputLoad) == 0)
                    retained = poisonedOutputLoad;
                else if (std::strcmp (expected.id, parameters::originalPerformance) == 0)
                    retained = poisonedOriginalTiming;
                else if (std::strcmp (expected.id, parameters::outputCapacitance) == 0)
                    retained = poisonedOutputCapacitance;
                else if (std::strcmp (expected.id, parameters::outputRoute) == 0)
                    retained = poisonedOutputRoute;
                else if (std::strcmp (expected.id, parameters::headphoneLoad) == 0)
                    retained = poisonedHeadphoneLoad;
                expect (std::abs (parameterValue (processor, expected.id)
                                 - retained)
                            <= expected.tolerance,
                        std::string ("program ") + std::to_string (program)
                            + " moved a non-program parameter: "
                            + expected.id);
                continue;
            }
            expect (std::abs (parameterValue (processor, expected.id)
                             - recalledValues[index]) <= expected.tolerance,
                    std::string ("program ") + std::to_string (program)
                        + " did not restore parameter " + expected.id);
        }
        expect (! processor.currentProgramIsEdited(),
                std::string ("program ") + std::to_string (program)
                    + " remains edited after complete recall");
    }
}

void testEveryPanelLegendFitsInTheRealFont()
{
    const auto boldFont = [] (float height) {
        auto font = juce::Font (juce::FontOptions (height, juce::Font::bold));
        font.setHorizontalScale (panel::typefaceHorizontalScale);
        return font;
    };
    const auto engravedFont = [] (float height) {
        auto font = juce::Font (juce::FontOptions (height, juce::Font::bold));
        font.setExtraKerningFactor (0.045f);
        return font;
    };
    // expect() takes a std::string; every message here is built as a
    // juce::String, so it is converted at the point of use.
    const auto say = [] (const juce::String& text) { return text.toStdString(); };

    const auto expectHeaderFits = [&] (const panel::Section& section,
                                       float scale,
                                       const char* sizeName)
    {
        if (section.y >= panel::performanceDeckTop)
            return;

        const float available = (section.width - 4.0f) * scale;

        float titleSize = juce::jmax (11.0f,
                                       panel::sectionHeadingPointSize * scale);
        const float natural = juce::GlyphArrangement::getStringWidth (
            engravedFont (titleSize), section.displayTitle);
        if (natural > available && natural > 0.0f)
            titleSize *= available / natural;
        titleSize = juce::jmax (9.5f, titleSize);

        const float drawn = juce::GlyphArrangement::getStringWidth (
            engravedFont (titleSize), section.displayTitle);
        expect (drawn <= available + 0.1f,
                say (juce::String (sizeName) + " section heading is truncated: "
                     + section.displayTitle + " needs "
                      + juce::String (drawn, 1) + " in "
                      + juce::String (available, 1)));
        expect (drawn + 18.0f * scale < section.width * scale,
                say (juce::String (sizeName)
                     + " section heading has no room for both spans: "
                     + section.displayTitle));
        expect (titleSize <= panel::headerHeight * scale + 0.1f,
                say (juce::String (sizeName)
                     + " section heading is vertically clipped: "
                     + section.displayTitle));
    };

    const float defaultScale = juce::jmin (
        static_cast<float> (panel::defaultEditorWidth) / panel::panelWidth(),
        static_cast<float> (panel::defaultEditorHeight) / panel::editorHeight);
    const float minimumScale = juce::jmin (
        static_cast<float> (panel::minimumEditorWidth) / panel::panelWidth(),
        static_cast<float> (panel::minimumEditorHeight) / panel::editorHeight);
    const float maximumScale = juce::jmin (
        static_cast<float> (panel::maximumEditorWidth) / panel::panelWidth(),
        static_cast<float> (panel::maximumEditorHeight) / panel::editorHeight);
    for (const auto& section : panel::sections())
    {
        expectHeaderFits (section, defaultScale, "default-size");
        expectHeaderFits (section, minimumScale, "minimum-size");
        expectHeaderFits (section, maximumScale, "maximum-size");
    }

    for (const auto& control : panel::controls())
    {
        if (control.kind == panel::ControlKind::Slider
            || control.kind == panel::ControlKind::Knob
            || control.kind == panel::ControlKind::Steps)
        {
            const float drawn = juce::GlyphArrangement::getStringWidth (
                boldFont (panel::labelPointSize), control.label);
            expect (drawn <= control.labelWidth,
                    say (juce::String ("slider legend is truncated: ") + control.label
                         + " needs " + juce::String (drawn, 1) + " in "
                         + juce::String (control.labelWidth, 1)));
            expect (panel::textWidth (control.label, panel::labelPointSize, true)
                        >= drawn,
                    say (juce::String ("the width model under-estimates ")
                         + control.label));
        }
        else if (std::strcmp (control.label, "PULSE") != 0
                 && std::strcmp (control.label, "SAW") != 0
                 && std::strcmp (control.label, "16'") != 0
                 && std::strcmp (control.label, "8'") != 0
                 && std::strcmp (control.label, "4'") != 0)
        {
            const float size = panel::buttonPointSizeFor (control);
            expect (size >= panel::buttonPointSizeMin,
                    say (juce::String ("button legend is set too small to read: ")
                         + control.label));
            const float drawn =
                juce::GlyphArrangement::getStringWidth (boldFont (size), control.label);
            expect (drawn <= control.width,
                    say (juce::String ("button legend is truncated: ") + control.label
                         + " needs " + juce::String (drawn, 1) + " in "
                         + juce::String (control.width, 1)));
        }
    }

    // The nominal layout can fit while the smallest supported editor silently
    // turns ten-point legends into eight-point ones. Check the actual font and
    // the actual scaled boxes at the resize floor as a separate contract.
    for (const auto& control : panel::controls())
    {
        if (control.kind == panel::ControlKind::Slider
            || control.kind == panel::ControlKind::Knob
            || control.kind == panel::ControlKind::Steps)
        {
            const float size = juce::jmax (10.5f,
                                           panel::labelPointSize * minimumScale);
            const float drawn = juce::GlyphArrangement::getStringWidth (
                boldFont (size), control.label);
            expect (drawn <= control.labelWidth * minimumScale,
                    say (juce::String ("minimum-size slider legend is truncated: ")
                         + control.label));
            continue;
        }

        // These are fixed vector marks at runtime; their accessible names do
        // not constrain the visible icon's point size.
        if (std::strcmp (control.label, "PULSE") == 0
            || std::strcmp (control.label, "SAW") == 0
            || std::strcmp (control.label, "16'") == 0
            || std::strcmp (control.label, "8'") == 0
            || std::strcmp (control.label, "4'") == 0)
            continue;

        const float size = panel::buttonPointSizeFor (
            control.label, control.width * minimumScale,
            control.height * minimumScale);
        expect (size >= panel::buttonPointSizeMin,
                say (juce::String ("minimum-size button legend is too small: ")
                     + control.label));
    }
}

void testQualitySelectorDrivesTheEngine()
{
    // The panel's own selector, driven the way a player drives it, all the way
    // through to the factor the engine settles on. A control that reads back
    // correctly but never reaches the audio thread is the failure this catches.
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot drive the quality selector without an editor");
    if (editor == nullptr)
        return;

    auto* box = findDescendantComboBox (*editor, "Quality");
    expect (box != nullptr, "the editor is missing the QUALITY selector");
    if (box == nullptr)
        return;
    expect (box->getNumItems() == YouKnowAudioProcessor::qualityChoiceCount,
            "the QUALITY selector does not offer every rung of the ladder");

    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;

    for (int choice = YouKnowAudioProcessor::qualityChoiceCount; --choice >= 0;)
    {
        const int factor =
            YouKnowAudioProcessor::oversamplingFactorForChoice (choice);
        const auto where = std::to_string (factor) + "x";
        box->setSelectedItemIndex (choice, juce::sendNotificationSync);
        expect (juce::roundToInt (parameterValue (processor, parameters::quality))
                    == choice,
                "selecting " + where + " did not move the quality parameter");

        // The engine defers a rate change until the output path is quiet; with
        // nothing sounding, a few blocks are enough for it to go through.
        for (int block = 0; block < 400; ++block)
        {
            buffer.clear();
            processor.processBlock (buffer, midi);
        }
        expect (processor.getOversamplingFactorForDisplay() == factor,
                "the engine never reached " + where
                    + " after the panel selected it");
        expect (bufferIsFinite (buffer),
                "the engine emitted a non-finite sample at " + where);
    }

    // And back up again, so the ladder is exercised in both directions.
    box->setSelectedItemIndex (YouKnowAudioProcessor::qualityChoiceCount - 1,
                               juce::sendNotificationSync);
    for (int block = 0; block < 400; ++block)
    {
        buffer.clear();
        processor.processBlock (buffer, midi);
    }
    expect (processor.getOversamplingFactorForDisplay() == 4,
            "the engine never climbed back to the deepest rung");

    processor.releaseResources();
}

void testEveryInteractiveEditorControlExplainsItself()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot audit contextual help without an editor");
    if (editor == nullptr)
        return;

    int interactiveCount = 0;
    const auto audit = [&interactiveCount] (auto&& self,
                                            juce::Component& parent) -> void
    {
        for (int index = 0; index < parent.getNumChildComponents(); ++index)
        {
            auto* component = parent.getChildComponent (index);
            const bool isInteractive =
                dynamic_cast<juce::Slider*> (component) != nullptr
                || dynamic_cast<juce::Button*> (component) != nullptr
                || dynamic_cast<juce::ComboBox*> (component) != nullptr
                || dynamic_cast<juce::MidiKeyboardComponent*> (component) != nullptr
                || dynamic_cast<YouKnowPerformanceLever*> (component) != nullptr;
            if (isInteractive)
            {
                ++interactiveCount;
                const auto identity = component->getName().isNotEmpty()
                    ? component->getName().toStdString()
                    : std::string ("unnamed interactive control");
                if (component->isEnabled())
                    expect (component->getWantsKeyboardFocus(),
                            identity + " is absent from keyboard traversal");
                expect (component->hasFocusOutline(),
                        identity + " has no visible keyboard-focus indicator");
                auto* tooltipClient = dynamic_cast<juce::TooltipClient*> (component);
                expect (tooltipClient != nullptr,
                        identity + " cannot supply contextual help");
                if (tooltipClient != nullptr)
                {
                    const auto tooltip = tooltipClient->getTooltip().trim();
                    expect (tooltip.length() >= 24,
                            identity + " has no meaningful contextual help");
                    expect (tooltip != component->getName(),
                            identity + " help merely repeats the control name");
                }
            }
            else
            {
                // A public composite control owns its private JUCE children.
                // Recurse only through non-interactive containers, otherwise
                // hidden keyboard scroll buttons and ComboBox labels would be
                // mistaken for additional product controls.
                self (self, *component);
            }
        }
    };
    audit (audit, *editor);

    // Fourteen extension knobs, twelve utility buttons plus QUALITY, VCF SOLVER,
    // Unison Phase and Chorus Mono selectors, six factory/custom
    // patch controls, twenty-one original-programmer controls, the keybed and the bender.
    // Disabled hardware-only keys remain public so their help explains why
    // the immutable factory bank cannot perform that operation.
    constexpr int expectedInteractiveCount =
        panel::controlCount + 14 + 16 + 6 + 21 + 1 + 1;
    expect (interactiveCount == expectedInteractiveCount,
            "the contextual-help audit did not cover every interactive control");
    expect (findDescendantButtonWithText (*editor, "SEND") == nullptr,
            "the removed SEND operation returned to the compact editor");
    expect (findDescendantNamed (*editor, "MIDI channel") == nullptr,
            "the removed MIDI-channel key returned to the programmer");
}

// The characters a laid-out arrangement actually carries, spaces removed.
// Not the same as the source text's characters: shapers substitute ligatures,
// so "off." can come back as three glyphs rather than four. Comparing counts
// against the source therefore reports a truncation that did not happen --
// what a cut body loses is its tail, so that is what gets compared.
juce::String laidOutGlyphs (juce::GlyphArrangement& arrangement)
{
    juce::String drawn;
    for (int index = 0; index < arrangement.getNumGlyphs(); ++index)
        drawn << arrangement.getGlyph (index).getCharacter();
    return drawn.removeCharacters (" ");
}

// The same text shaped with nothing to bump into, so its tail is the tail the
// bounded layout has to reach.
juce::String untruncatedGlyphs (const juce::Font& font, const juce::String& text)
{
    juce::GlyphArrangement reference;
    reference.addFittedText (font, text, 0.0f, 0.0f, 1.0e6f, 1.0e6f,
                             juce::Justification::centredLeft, 1, 1.0f);
    return laidOutGlyphs (reference);
}

// The strip is the only place a control's explanation appears -- there is no
// floating tooltip window -- so it has to print the whole of it. JUCE cannot
// condense at a minimum horizontal scale of one, so an overlong body was
// ellipsised: the QUALITY selector's help lost its last sentence at the
// smaller editor sizes. This drives every component in the editor that carries
// help, at both extremes of the resize range and at the default, and rebuilds
// exactly the arrangement paint draws.
void testHelpStripPrintsEveryExplanationInFull()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> base (processor.createEditor());
    auto* editor = dynamic_cast<YouKnowAudioProcessorEditor*> (base.get());
    expect (editor != nullptr, "cannot test the contextual-help strip");
    if (editor == nullptr)
        return;

    auto* help = dynamic_cast<YouKnowContextHelp*> (
        findDescendantNamed (*editor, "Context help"));
    expect (help != nullptr, "the editor has no fixed contextual-help strip");
    if (help == nullptr)
        return;

    // Every component that can become the help target.
    std::vector<juce::Component*> targets;
    const std::function<void (juce::Component&)> collect =
        [&targets, &collect] (juce::Component& parent)
    {
        for (auto* child : parent.getChildren())
        {
            if (auto* client = dynamic_cast<juce::TooltipClient*> (child))
                if (client->getTooltip().trim().isNotEmpty())
                    targets.push_back (child);
            collect (*child);
        }
    };
    collect (*editor);
    expect (targets.size() >= 40,
            "the help-fit sweep found almost nothing to explain");

    const std::array<juce::Point<int>, 3> sizes {
        juce::Point<int> { panel::minimumEditorWidth, panel::minimumEditorHeight },
        juce::Point<int> { panel::defaultEditorWidth, panel::defaultEditorHeight },
        juce::Point<int> { panel::maximumEditorWidth, panel::maximumEditorHeight },
    };

    int checked = 0;
    for (const auto size : sizes)
    {
        editor->setSize (size.x, size.y);
        editor->resized();

        for (auto* target : targets)
        {
            help->showFor (target, editor->parameterValueTextFor (target));
            const auto text = help->getHelpText();
            if (text.isEmpty())
                continue;

            const auto layout = help->bodyLayout();
            const juce::Font font { juce::FontOptions (layout.headingPointSize) };
            juce::GlyphArrangement arrangement;
            arrangement.addFittedText (
                font, text,
                static_cast<float> (layout.body.getX()),
                static_cast<float> (layout.body.getY()),
                static_cast<float> (layout.body.getWidth()),
                static_cast<float> (layout.body.getHeight()),
                juce::Justification::centredLeft, layout.maximumLines, 1.0f);

            // JUCE stops adding glyphs when it runs out of lines, usually with
            // no ellipsis to show for it, so what a cut body loses is its
            // tail. Require the tail the same text reaches with nothing to
            // bump into.
            const auto drawn = laidOutGlyphs (arrangement);
            const auto whole = untruncatedGlyphs (font, text);
            const auto tail = whole.getLastCharacters (
                juce::jmin (12, whole.length()));
            expect (! drawn.containsChar (juce::juce_wchar (0x2026))
                        && drawn.endsWith (tail),
                    std::string ("the help strip truncated the explanation of ")
                        + target->getName().toStdString() + " at "
                        + std::to_string (size.x) + "x"
                        + std::to_string (size.y) + ": drew "
                        + std::to_string (drawn.length()) + " of "
                        + std::to_string (whole.length()) + " glyphs, ending '"
                        + drawn.getLastCharacters (12).toStdString()
                        + "' rather than '" + tail.toStdString() + "'");
            ++checked;
        }
    }
    expect (checked >= 120, "the help-fit sweep checked almost nothing");

    // Guard the guard: a body far too long for the strip must be reported, or
    // the sweep above would pass by being blind rather than by the help fitting.
    editor->setSize (panel::minimumEditorWidth, panel::minimumEditorHeight);
    editor->resized();
    // The filler repeats, so the tail has to be something that appears once:
    // a suffix check against a repeating string matches its own middle.
    help->showNotice ("GUARD",
                      juce::String::repeatedString ("overlong ", 200)
                          + "and this last clause has to survive.");
    const auto overlong = help->bodyLayout();
    juce::GlyphArrangement guardArrangement;
    guardArrangement.addFittedText (
        juce::Font (juce::FontOptions (overlong.headingPointSize)),
        help->getHelpText(),
        static_cast<float> (overlong.body.getX()),
        static_cast<float> (overlong.body.getY()),
        static_cast<float> (overlong.body.getWidth()),
        static_cast<float> (overlong.body.getHeight()),
        juce::Justification::centredLeft, overlong.maximumLines, 1.0f);
    const auto guardDrawn = laidOutGlyphs (guardArrangement);
    const auto guardWhole = untruncatedGlyphs (
        juce::Font (juce::FontOptions (overlong.headingPointSize)),
        help->getHelpText());
    expect (! guardDrawn.endsWith (guardWhole.getLastCharacters (12)),
            "the help-fit check cannot detect a body that does not fit");

    editor->setSize (panel::defaultEditorWidth, panel::defaultEditorHeight);
    editor->resized();
}

void testPersistentContextHelpAndValueBubbles()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test the contextual-help strip");
    if (editor == nullptr)
        return;

    auto* help = dynamic_cast<YouKnowContextHelp*> (
        findDescendantNamed (*editor, "Context help"));
    expect (help != nullptr, "the editor has no fixed contextual-help strip");
    if (help == nullptr)
        return;

    const auto idleText = help->getHelpText();
    const auto stableBounds = help->getBounds();
    expect (help->getHelpTitle() == "HELP" && idleText.length() >= 24,
            "the help strip has no useful idle prompt");
    auto helpAccessibility = help->createAccessibilityHandler();
    auto* accessibleHelp = helpAccessibility->getValueInterface();
    expect (helpAccessibility->getRole() == juce::AccessibilityRole::staticText
                && accessibleHelp != nullptr && accessibleHelp->isReadOnly(),
            "the context-help strip is not exposed as read-only text");
    if (accessibleHelp != nullptr)
        expect (accessibleHelp->getCurrentValueAsString().contains (idleText),
                "the context-help accessibility value omitted its visible text");
    expect (! containsTooltipWindow (*editor),
            "descriptive help still creates a floating TooltipWindow");

    for (const auto* name : { "FREQ", "Quality", "Patch selector",
                              "Playable keyboard", "Status display",
                              "Pitch and modulation lever", "Output connections" })
    {
        auto* target = findDescendantNamed (*editor, name);
        expect (target != nullptr,
                std::string ("cannot route contextual help for ") + name);
        if (target == nullptr)
            continue;
        auto* client = dynamic_cast<juce::TooltipClient*> (target);
        expect (client != nullptr,
                std::string (name) + " has no TooltipClient source");
        if (client == nullptr)
            continue;

        help->showFor (target);
        expect (help->getHelpText() == client->getTooltip().trim(),
                std::string ("the help strip changed the explanation for ") + name);
        if (accessibleHelp != nullptr)
            expect (accessibleHelp->getCurrentValueAsString().contains (
                        help->getHelpText()),
                    std::string ("accessible help did not update for ") + name);
        expect (help->getHelpTitle().isNotEmpty()
                    && help->getHelpTitle() != "HELP",
                std::string ("the help strip omitted the title for ") + name);
        expect (help->getBounds() == stableBounds,
                "the fixed help area moved when its content changed");
    }

    auto* patchBox = dynamic_cast<juce::ComboBox*> (
        findDescendantNamed (*editor, "Patch selector"));
    expect (patchBox != nullptr && patchBox->getNumChildComponents() > 0,
            "the patch selector has no nested child to exercise help routing");
    if (patchBox != nullptr && patchBox->getNumChildComponents() > 0)
    {
        help->showFor (patchBox->getChildComponent (0));
        expect (help->getHelpText() == patchBox->getTooltip().trim(),
                "context help did not climb from a ComboBox child");
    }

    help->showFor (editor.get());
    expect (help->getHelpTitle() == "HELP" && help->getHelpText() == idleText,
            "an unannotated area left stale contextual help behind");
    expect (help->getHelpValue().isEmpty(),
            "the idle help strip is showing a stale control value");

    // The strip carries the hovered control's current setting as well as its
    // explanation, so a value can be read without starting a drag. The text has
    // to be the parameter's own, or the strip and JUCE's drag bubble would
    // disagree about units on the same control.
    auto* ourEditor = dynamic_cast<YouKnowAudioProcessorEditor*> (editor.get());
    expect (ourEditor != nullptr, "the editor is not this instrument's editor");
    if (ourEditor != nullptr)
    {
        const std::pair<const char*, const char*> valued[] = {
            { "FREQ", parameters::cutoff },
            { "RES", parameters::resonance },
            { "A", parameters::attack },
            { "Unit Character", parameters::calibration },
            { "Quality", parameters::quality }
        };
        for (const auto& entry : valued)
        {
            auto* target = findDescendantNamed (*editor, entry.first);
            expect (target != nullptr,
                    std::string ("cannot value-check help for ") + entry.first);
            auto* parameter = processor.parameters.getParameter (entry.second);
            if (target == nullptr || parameter == nullptr)
                continue;

            const auto reported = ourEditor->parameterValueTextFor (target);
            expect (reported.isNotEmpty(),
                    std::string ("the help strip has no value for ")
                        + entry.first);
            expect (reported.startsWith (
                        parameter->getCurrentValueAsText().trim()),
                    std::string ("the help strip disagrees with the parameter "
                                 "for ") + entry.first);

            help->showFor (target, reported);
            expect (help->getHelpValue() == reported,
                    std::string ("the help strip dropped the value for ")
                        + entry.first);
            expect (help->getBounds() == stableBounds,
                    "the fixed help area moved when a value appeared");
        }

        // Components that are not parameter controls must not invent one.
        for (const auto* name : { "Pitch and modulation lever",
                                  "Playable keyboard", "Status display",
                                  "Reload patch" })
        {
            auto* target = findDescendantNamed (*editor, name);
            if (target == nullptr)
                continue;
            expect (ourEditor->parameterValueTextFor (target).isEmpty(),
                    std::string ("the help strip invented a value for ") + name);
        }

        // MODE is one three-state assigner represented by two original POLY
        // contacts and a convenience UNISON key. None can report one pair bit
        // and fully describe the mode, so all three print the pair's result.
        const auto setPoly = [&processor] (const char* id, bool on) {
            if (auto* target = processor.parameters.getParameter (id))
            {
                target->beginChangeGesture();
                target->setValueNotifyingHost (target->convertTo0to1 (on ? 1.0f : 0.0f));
                target->endChangeGesture();
            }
        };
        const std::pair<std::array<bool, 2>, const char*> modes[] = {
            { { true, false },  "Poly 1" },
            { { false, true },  "Poly 2" },
            { { true, true },   "Unison" }
        };
        for (const auto& mode : modes)
        {
            setPoly (parameters::poly1, mode.first[0]);
            setPoly (parameters::poly2, mode.first[1]);
            for (const auto* latch : { "POLY 1", "POLY 2", "UNISON" })
            {
                auto* target = findDescendantNamed (*editor, latch);
                expect (target != nullptr,
                        std::string ("the panel has no ") + latch + " latch");
                if (target == nullptr)
                    continue;
                expect (ourEditor->parameterValueTextFor (target) == mode.second,
                        std::string ("hovering ") + latch + " reports \""
                            + ourEditor->parameterValueTextFor (target).toStdString()
                            + "\" instead of the selected mode \"" + mode.second
                            + "\"");
            }
        }
        setPoly (parameters::poly1, true);
        setPoly (parameters::poly2, false);

        // The chorus pair is likewise one categorical value. Its legacy host
        // choice has only three names, so the fourth live state must still
        // report its own literal value from all four selectors.
        const std::pair<std::array<bool, 2>, const char*> chorusModes[] = {
            { { false, false }, "Off" },
            { { true, false },  "I" },
            { { false, true },  "II" },
            { { true, true },   "I+II" }
        };
        for (const auto& mode : chorusModes)
        {
            setPoly (parameters::chorusI, mode.first[0]);
            setPoly (parameters::chorusII, mode.first[1]);
            for (const auto* selector : { "OFF", "I", "II", "I+II" })
            {
                auto* target = findDescendantNamed (*editor, selector);
                expect (target != nullptr,
                        std::string ("the panel has no chorus ") + selector
                            + " selector");
                if (target != nullptr)
                    expect (ourEditor->parameterValueTextFor (target)
                                == mode.second,
                            std::string ("hovering chorus ") + selector
                                + " did not report " + mode.second);
            }
        }
        setPoly (parameters::chorusI, false);
        setPoly (parameters::chorusII, false);
    }

    // Numeric readouts are JUCE Slider popups, independent of the removed
    // descriptive TooltipWindow. Exercise every no-text-box slider so the new
    // fixed help presentation cannot silently remove exact values.
    std::vector<juce::Slider*> sliders;
    collectDescendantsOfType (*editor, sliders);
    int expectedSliders = 14; // Extension knobs, including visible Output Trim.
    for (const auto& control : panel::controls())
        if (control.kind == panel::ControlKind::Slider
            || control.kind == panel::ControlKind::Knob
            || control.kind == panel::ControlKind::Steps)
            ++expectedSliders;
    expect (static_cast<int> (sliders.size()) == expectedSliders,
            "the value-bubble audit missed a slider");

    for (auto* slider : sliders)
    {
        const double previous = slider->getValue();
        help->showFor (slider);
        const auto helpBeforeValuePopup = help->getHelpText();
        const auto centre = slider->getLocalBounds().getCentre().toFloat();
        slider->mouseDown (mouseEventFor (
            *slider, centre,
            juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
        expect (slider->getCurrentPopupDisplay() != nullptr,
                slider->getName().toStdString()
                    + " has no numeric value bubble while being adjusted");
        expect (help->getHelpText() == helpBeforeValuePopup,
                slider->getName().toStdString()
                    + " replaced its explanation with the numeric popup");
        slider->mouseUp (mouseEventFor (*slider, centre, {}));
        slider->setValue (previous, juce::sendNotificationSync);
    }

    help->showNotice ("PATCH SAVED", "Saved the current tone.");
    help->showFor (patchBox);
    expect (help->getHelpTitle() == "PATCH SAVED"
                && help->getHelpText() == "Saved the current tone."
                && help->getHelpValue().isEmpty(),
            "hover polling hid the patch-file result before it could be read");
    help->showIdle();
    expect (help->getHelpTitle() == "PATCH SAVED",
            "idle polling hid the patch-file result before it could be read");
}

void testEditorContrastAndFocusContract()
{
    constexpr double minimumTextContrast = 4.5;
    constexpr double minimumFocusContrast = 3.0;

    const auto text = paletteColour (panel::colour::text);
    const auto textDim = paletteColour (panel::colour::textDim);
    const auto scope = paletteColour (panel::colour::scope);
    const auto headingInk = paletteColour (panel::colour::heading)
                                .withAlpha (0.90f);
    for (const auto colour : { panel::colour::faceplate, panel::colour::blueBar,
                               panel::colour::redBar })
    {
        const auto plate = paletteColour (colour);
        expect (contrastRatio (compositeOver (headingInk, plate), plate)
                    >= minimumTextContrast,
                "section-heading text falls below 4.5:1 on the panel or colour bars");
    }

    YouKnowLookAndFeel lookAndFeel;
    const auto popupBackground = lookAndFeel.findColour (
        juce::PopupMenu::backgroundColourId);
    const auto popupHighlight = compositeOver (
        lookAndFeel.findColour (
            juce::PopupMenu::highlightedBackgroundColourId),
        popupBackground);
    expect (contrastRatio (
                lookAndFeel.findColour (
                    juce::PopupMenu::highlightedTextColourId),
                popupHighlight) >= minimumTextContrast,
            "selected patch-menu text falls below 4.5:1");
    expect (contrastRatio (textDim,
                           paletteColour (panel::colour::faceplateHigh))
                >= minimumTextContrast,
            "inactive secondary-button text falls below 4.5:1");

    juce::Component focusTarget;
    focusTarget.setBounds (0, 0, 80, 32);
    expect (lookAndFeel.createFocusOutlineForComponent (focusTarget) != nullptr,
            "the panel look-and-feel has no native JUCE focus outline");

    const auto focusSurfaces = std::to_array<juce::Colour> ({
        paletteColour (panel::colour::faceplate),
        paletteColour (panel::colour::faceplateHigh),
        paletteColour (panel::colour::faceplateLow),
        paletteColour (panel::colour::accentMuted),
        paletteColour (panel::colour::accent),
        paletteColour (panel::colour::control),
        paletteColour (panel::colour::scope)
    });
    for (const auto surface : focusSurfaces)
        expect (std::max (contrastRatio (scope, surface),
                          contrastRatio (text, surface))
                    >= minimumFocusContrast,
                "neither ring of the dual-tone focus outline reaches 3:1");
}

void testKeyboardFocusAndHoverShareContextHelp()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    auto* ourEditor = dynamic_cast<YouKnowAudioProcessorEditor*> (editor.get());
    auto* help = editor != nullptr
        ? dynamic_cast<YouKnowContextHelp*> (
              findDescendantNamed (*editor, "Context help"))
        : nullptr;
    auto* frequency = editor != nullptr
        ? findDescendantNamed (*editor, "FREQ") : nullptr;
    auto* quality = editor != nullptr
        ? findDescendantNamed (*editor, "Quality") : nullptr;
    auto* patchBox = editor != nullptr
        ? findDescendantNamed (*editor, "Patch selector") : nullptr;
    expect (ourEditor != nullptr && help != nullptr && frequency != nullptr
                && quality != nullptr && patchBox != nullptr,
            "cannot test keyboard-focused contextual help");
    if (ourEditor == nullptr || help == nullptr || frequency == nullptr
        || quality == nullptr || patchBox == nullptr)
        return;

    const auto frequencyValue = ourEditor->parameterValueTextFor (frequency);
    ourEditor->refreshContextHelp (patchBox, frequency, false);
    expect (help->getHelpTitle() == "FREQ"
                && help->getHelpValue() == frequencyValue
                && frequencyValue.isNotEmpty(),
            "keyboard focus does not drive contextual help and exact values");

    ourEditor->refreshContextHelp (patchBox, frequency, true);
    expect (help->getHelpTitle() == "PATCH SELECTOR"
                && help->getHelpValue().isEmpty(),
            "real pointer movement does not restore hover help");

    const auto qualityValue = ourEditor->parameterValueTextFor (quality);
    ourEditor->refreshContextHelp (patchBox, quality, false);
    expect (help->getHelpTitle() == "QUALITY"
                && help->getHelpValue() == qualityValue
                && qualityValue.isNotEmpty(),
            "a subsequent keyboard-focus change does not reclaim help");
}

void testColdStartProgramAndEditorAreInSync()
{
    YouKnowAudioProcessor processor;
    expect (processor.getCurrentProgram() == 0,
            "a cold processor does not select INIT");
    expect (! processor.currentProgramIsEdited(),
            "a cold processor's controls do not match INIT");

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot inspect cold-start editor state");
    if (editor == nullptr)
        return;

    auto* patchBox = dynamic_cast<juce::ComboBox*> (
        findDescendantNamed (*editor, "Patch selector"));
    expect (patchBox != nullptr && patchBox->getSelectedId() == 1
                && patchBox->getText() == processor.getProgramName (0),
            "the cold preset selector does not show INIT");

    auto* programState = dynamic_cast<juce::Label*> (
        findDescendantNamed (*editor, "Program state"));
    expect (programState != nullptr && programState->isVisible()
                && programState->getText() == "LOADED",
            "the cold editor does not report its untouched INIT as loaded");

    struct SliderSync { const char* name; const char* parameter; };
    constexpr auto sliders = std::to_array<SliderSync> ({
        { "FREQ", parameters::cutoff },
        { "A", parameters::attack },
        { "Transpose", parameters::transpose },
        { "Unit Character", parameters::calibration },
    });
    for (const auto& expected : sliders)
    {
        auto* slider = dynamic_cast<juce::Slider*> (
            findDescendantNamed (*editor, expected.name));
        expect (slider != nullptr,
                std::string ("cold editor is missing ") + expected.name);
        if (slider != nullptr)
            expect (std::abs (static_cast<float> (slider->getValue())
                             - parameterValue (processor, expected.parameter))
                        < 1.0e-5f,
                    std::string (expected.name)
                        + " is out of sync with the selected INIT program");
    }

    auto* saw = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "SAW"));
    expect (saw != nullptr
                && saw->getToggleState()
                       == (parameterValue (processor, parameters::saw) > 0.5f),
            "the cold waveform switch is out of sync with INIT");
}

void testEditorReloadButtonDiscardsPatchEdits()
{
    YouKnowAudioProcessor processor;
    processor.setCurrentProgram (3);
    const float storedCutoff = processor.programPatch (3).cutoff;
    const float storedVolume = presets::factoryBank()[2].controls.volume;
    setParameterValue (processor, parameters::volume, 0.42f);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test reload without an editor");
    if (editor == nullptr)
        return;

    HostChangeRecorder hostChanges;
    processor.addListener (&hostChanges);
    const auto expectOnlyProgramChanged = [&] (const char* action)
    {
        expect (hostChanges.changeCount == 1,
                std::string (action) + " did not notify the host exactly once");
        expect (hostChanges.lastDetails.programChanged,
                std::string (action) + " omitted programChanged");
        expect (! hostChanges.lastDetails.latencyChanged,
                std::string (action) + " falsely reported a latency change");
        expect (! hostChanges.lastDetails.parameterInfoChanged,
                std::string (action) + " falsely requested a parameter rescan");
        expect (! hostChanges.lastDetails.nonParameterStateChanged,
                std::string (action) + " falsely reported non-parameter state");
    };

    setParameterValue (processor, parameters::cutoff, 0.137f);
    expect (processor.currentProgramIsEdited(),
            "the reload regression did not create a patch edit");

    auto* reload = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "Reload patch"));
    expect (reload != nullptr, "the editor has no explicit Reload patch button");
    if (reload != nullptr)
    {
        expect (static_cast<bool> (reload->onClick),
                "the Reload patch button has no action");
        if (reload->onClick)
        {
            hostChanges.clear();
            reload->onClick();
            expectOnlyProgramChanged ("Reload patch");
        }
    }

    expect (! processor.currentProgramIsEdited(),
            "Reload patch did not discard the current edits");
    expect (std::abs (parameterValue (processor, parameters::cutoff) - storedCutoff)
                < 1.0e-6f,
            "Reload patch did not restore the selected program's cutoff");
    expect (std::abs (parameterValue (processor, parameters::volume) - storedVolume)
                < 1.0e-6f,
            "Reload patch did not restore the product program's volume");

    // The tone part of EDITED intentionally follows the hardware's 7-bit patch
    // memory. A sub-step host value can therefore sound/encode identically
    // while still differing from the exact factory float. RELOAD must restore
    // that exact source value even though the label quite correctly stays off.
    const float sameByteCutoff = storedCutoff + 0.001f;
    setParameterValue (processor, parameters::cutoff, sameByteCutoff);
    expect (! processor.currentProgramIsEdited(),
            "a cutoff move inside one hardware byte step marked the patch edited");
    expect (std::abs (parameterValue (processor, parameters::cutoff) - storedCutoff)
                > 1.0e-5f,
            "the reload sub-step fixture did not move the live control");
    if (reload != nullptr && reload->onClick)
    {
        hostChanges.clear();
        reload->onClick();
        expectOnlyProgramChanged ("second Reload patch");
    }
    expect (std::abs (parameterValue (processor, parameters::cutoff) - storedCutoff)
                < 1.0e-6f,
            "Reload patch skipped an unlabelled sub-byte control difference");

    auto* previous = findDescendantButtonWithText (*editor, "<");
    expect (previous != nullptr, "the editor has no previous-program button");
    if (previous != nullptr && previous->onClick)
    {
        hostChanges.clear();
        previous->onClick();
        expect (processor.getCurrentProgram() == 2,
                "the previous-program button did not step the selection");
        expectOnlyProgramChanged ("Previous patch");
    }

    processor.removeListener (&hostChanges);
}

void testEditorRandomizeStrengthsAndReset()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test utility actions without an editor");
    if (editor == nullptr)
        return;

    struct RandomizeAction
    {
        const char* label;
        float maximumMovement;
    };
    constexpr auto actions = std::to_array<RandomizeAction> ({
        { "DRIFT 1%",  0.01f },
        { "VARY 10%",  0.10f },
        { "MORPH 50%", 0.50f },
    });

    expect (! hasDescendantButtonWithTextPrefix (*editor, "RANDOMIZE"),
            "the editor still exposes an obsolete long RANDOMIZE legend");

    for (const auto& action : actions)
    {
        expect (countDescendantButtonsWithText (*editor, action.label) == 1,
                std::string ("the editor does not contain exactly one ")
                    + action.label + " button");
        auto* button = findDescendantButtonWithText (*editor, action.label);
        expect (button != nullptr,
                std::string ("the editor is missing ") + action.label);
        if (button == nullptr || ! button->onClick)
            continue;

        processor.setCurrentProgram (0);
        const int parameterCount = processor.getParameters().size();
        std::vector<float> before;
        before.reserve (static_cast<std::size_t> (parameterCount));
        for (const auto* parameter : processor.getParameters())
            before.push_back (parameter->getValue());

        button->onClick();
        bool movedSomething = false;
        for (int index = 0; index < parameterCount; ++index)
        {
            const float movement = std::abs (
                processor.getParameters()[index]->getValue()
                - before[static_cast<std::size_t> (index)]);
            movedSomething = movedSomething || movement > 1.0e-7f;
            expect (movement <= action.maximumMovement + 1.0e-6f,
                    std::string (action.label)
                        + " moved a parameter farther than its advertised strength");
        }
        expect (movedSomething,
                std::string (action.label) + " did not move any sound control");
    }

    processor.setCurrentProgram (0);
    const int parameterCount = processor.getParameters().size();
    std::vector<float> initValues;
    initValues.reserve (static_cast<std::size_t> (parameterCount));
    for (const auto* parameter : processor.getParameters())
        initValues.push_back (parameter->getValue());

    processor.setCurrentProgram (3);
    for (auto* parameter : processor.getParameters())
        parameter->setValueNotifyingHost (parameter->getValue() < 0.5f ? 0.87f : 0.13f);
    const float poisonedQuality =
        parameterValue (processor, parameters::quality);
    const float poisonedVcfTanh =
        parameterValue (processor, parameters::vcfTanhMode);
    const float poisonedVcfFastEarly =
        parameterValue (processor, parameters::vcfFastEarlyMode);

    const float poisonedOutputSelector =
        parameterValue (processor, parameters::outputSelector);
    const float poisonedOutputLoad =
        parameterValue (processor, parameters::outputLoad);
    const float poisonedOriginalTiming =
        parameterValue (processor, parameters::originalPerformance);
    const float poisonedOutputCapacitance =
        parameterValue (processor, parameters::outputCapacitance);
    const float poisonedOutputRoute = parameterValue (processor, parameters::outputRoute);
    const float poisonedHeadphoneLoad = parameterValue (processor, parameters::headphoneLoad);

    auto* reset = findDescendantButtonWithText (*editor, "INIT");
    expect (reset != nullptr, "the editor is missing INIT");
    expect (reset != nullptr && static_cast<bool> (reset->onClick),
            "INIT has no action");
    if (reset != nullptr && reset->onClick)
        reset->onClick();

    expect (processor.getCurrentProgram() == 0,
            "INIT did not select the complete INIT program");
    expect (! processor.currentProgramIsEdited(),
            "INIT left the program marked as edited");
    for (int index = 0; index < parameterCount; ++index)
    {
        const auto* parameter = processor.getParameters()[index];
        // The INIT key returns the panel to the initial patch, which is a patch
        // operation. Engine-policy choices are not in a patch, so they stay
        // where the player left them for the same reason program recall leaves
        // them alone -- and so does Aging, which describes the instrument
        // rather than the patch.
        if (parameter
                == processor.parameters.getParameter (parameters::quality)
            || parameter
                == processor.parameters.getParameter (parameters::vcfTanhMode)
            || parameter
                == processor.parameters.getParameter (
                    parameters::vcfFastEarlyMode)
            || parameter
                == processor.parameters.getParameter (
                    parameters::vcfSolverMode)
            || parameter
                == processor.parameters.getParameter (parameters::legacyHq)
            || parameter
                == processor.parameters.getParameter (parameters::aging)
            || parameter
                == processor.parameters.getParameter (parameters::pitchBend)
            || parameter
                == processor.parameters.getParameter (parameters::modulation)
            || parameter
                == processor.parameters.getParameter (parameters::outputSelector)
            || parameter
                == processor.parameters.getParameter (parameters::outputLoad)
            || parameter == processor.parameters.getParameter (parameters::originalPerformance)
            || parameter
                == processor.parameters.getParameter (parameters::outputCapacitance)
            || parameter == processor.parameters.getParameter (parameters::outputRoute)
            || parameter == processor.parameters.getParameter (parameters::headphoneLoad))
            continue;
        expect (std::abs (parameter->getValue()
                         - initValues[static_cast<std::size_t> (index)]) < 1.0e-6f,
                "INIT did not restore every initial control");
    }
    expect (std::abs (parameterValue (processor, parameters::quality)
                     - poisonedQuality) < 1.0e-6f,
            "INIT overruled the player's quality selection");
    expect (std::abs (parameterValue (processor, parameters::vcfTanhMode)
                     - poisonedVcfTanh) < 1.0e-6f,
            "INIT overruled the player's VCF tanh selection");
    expect (std::abs (parameterValue (
                         processor, parameters::vcfFastEarlyMode)
                     - poisonedVcfFastEarly) < 1.0e-6f,
            "INIT overruled the player's VCF Fast Early selection");
    expect (parameterValue (processor, parameters::outputSelector)
                    == poisonedOutputSelector
                && parameterValue (processor, parameters::outputLoad)
                    == poisonedOutputLoad
                && parameterValue (processor, parameters::outputCapacitance)
                    == poisonedOutputCapacitance
                && parameterValue (processor, parameters::outputRoute) == poisonedOutputRoute
                && parameterValue (processor, parameters::headphoneLoad) == poisonedHeadphoneLoad,
            "INIT overruled the player's output connections");
    expect (parameterValue (processor, parameters::originalPerformance) == poisonedOriginalTiming,
            "INIT overruled the player's performance timing");

    if (auto* preset = findDescendantComboBox (*editor))
        expect (preset->getSelectedId() == 1,
                "INIT did not bring the patch display back to its initial state");
    else
        expect (false, "INIT test could not find the patch display");
}

void testClickingTheSelectedRadioKeepsItsLampLit()
{
    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::range,
                       static_cast<float> (DcoRange::Eight));
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test radio buttons without an editor");
    if (editor == nullptr)
        return;

    auto* selected = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "8'"));
    expect (selected != nullptr, "the selected 8-foot range radio was not found");
    if (selected == nullptr)
        return;

    expect (! selected->getClickingTogglesState(),
            "a radio button still self-toggles before its parameter attachment");
    expect (selected->getToggleState(), "the selected range radio is not lit");
    expect (static_cast<bool> (selected->onClick),
            "the selected range radio has no click action");
    if (selected->onClick)
        selected->onClick();

    expect (selected->getToggleState(),
            "clicking the selected range radio extinguished its lamp");
    expect (std::abs (parameterValue (processor, parameters::range)
                     - static_cast<float> (DcoRange::Eight)) < 1.0e-6f,
            "clicking the selected range radio moved its parameter");
}

// A direct Chorus I or II press selects that single mode, while the dedicated
// I+II key selects both contacts. Those transitions are properties of a press.
// While the single-key selection ran from a ButtonAttachment it also ran for
// parameter-driven lamp updates, so a host
// automating Chorus I silently wrote Chorus II as well -- but only while the
// editor happened to be open, which made the rendered mode depend on whether
// the window was on screen. Keep automation passive while checking all four
// canonical lamps and button transitions.
void testChorusSelectionOnlyRunsForARealPress()
{
    YouKnowAudioProcessor processor;
    setParameterValue (processor, parameters::chorusI, 1.0f);
    setParameterValue (processor, parameters::chorusII, 1.0f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test the chorus interlock without an editor");
    if (editor == nullptr)
        return;

    auto* chorusOne = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "I"));
    auto* chorusTwo = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "II"));
    auto* chorusOff = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "OFF"));
    auto* chorusBoth = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "I+II"));
    expect (chorusOff != nullptr && chorusOne != nullptr && chorusTwo != nullptr
                && chorusBoth != nullptr,
            "the editor's four chorus buttons were not found");
    if (chorusOff == nullptr || chorusOne == nullptr || chorusTwo == nullptr
        || chorusBoth == nullptr)
        return;

    const auto expectLamps = [chorusOff, chorusOne, chorusTwo, chorusBoth] (
                                 bool off, bool one, bool two, bool both,
                                 const char* transition)
    {
        expect (chorusOff->getToggleState() == off
                    && chorusOne->getToggleState() == one
                    && chorusTwo->getToggleState() == two
                    && chorusBoth->getToggleState() == both,
                std::string ("the chorus lamps do not show ") + transition
                    + " (actual "
                    + (chorusOff->getToggleState() ? "1" : "0")
                    + (chorusOne->getToggleState() ? "1" : "0")
                    + (chorusTwo->getToggleState() ? "1" : "0")
                    + (chorusBoth->getToggleState() ? "1" : "0") + ")");
    };

    expect (! chorusOne->getClickingTogglesState()
                && ! chorusTwo->getClickingTogglesState()
                && ! chorusBoth->getClickingTogglesState(),
            "the chorus keys still drive their own lamps");
    expectLamps (false, false, false, true, "I+II");

    chorusBoth->onClick();
    expect (parameterValue (processor, parameters::chorusI) < 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "pressing the lit I+II key did not switch the chorus off");
    expectLamps (true, false, false, false, "Off after I+II");

    // A host lane -- or a preset recall, or a patch dump -- writing one of the
    // pair must leave the other exactly where it was.
    setParameterValue (processor, parameters::chorusI, 0.0f);
    setParameterValue (processor, parameters::chorusII, 1.0f);
    setParameterValue (processor, parameters::chorusI, 1.0f);
    expect (parameterValue (processor, parameters::chorusII) > 0.5f,
            "a host write to Chorus I moved Chorus II with the editor open");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f,
            "a host write to Chorus I did not take");

    // A direct single-mode press reduces I+II to that selected mode.
    chorusOne->onClick();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f,
            "pressing the Chorus I key did not engage it");
    expect (parameterValue (processor, parameters::chorusII) < 0.5f,
            "pressing the Chorus I key left Chorus II engaged");
    expectLamps (false, true, false, false, "Chorus I after I+II");

    // And pressing the lit key switches the chorus off, as on the panel.
    chorusOne->onClick();
    expect (parameterValue (processor, parameters::chorusI) < 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "pressing the lit Chorus I key did not switch the chorus off");
    expectLamps (true, false, false, false, "Off after a live switch");

    chorusTwo->onClick();
    expect (parameterValue (processor, parameters::chorusI) < 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "pressing the Chorus II key did not engage it");
    expectLamps (false, false, true, false, "Chorus II after a live switch");

    chorusBoth->onClick();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "pressing I+II did not engage both chorus contacts");
    expectLamps (false, false, false, true, "I+II after Chorus II");

    chorusOne->onClick();
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "switching back to Chorus I did not interlock the pair");
    expectLamps (false, true, false, false,
                 "Chorus I after switching back from I+II");

    // The lamps read their own parameters when the window opens, so a session
    // or patch recalled while the editor was shut shows the right key lit.
    setParameterValue (processor, parameters::chorusI, 1.0f);
    setParameterValue (processor, parameters::chorusII, 1.0f);
    editor.reset();
    std::unique_ptr<juce::AudioProcessorEditor> reopened (processor.createEditor());
    expect (reopened != nullptr, "the editor could not be reopened");
    if (reopened == nullptr)
        return;
    auto* reopenedOne = dynamic_cast<juce::Button*> (
        findDescendantNamed (*reopened, "I"));
    auto* reopenedTwo = dynamic_cast<juce::Button*> (
        findDescendantNamed (*reopened, "II"));
    auto* reopenedBoth = dynamic_cast<juce::Button*> (
        findDescendantNamed (*reopened, "I+II"));
    expect (reopenedOne != nullptr && reopenedTwo != nullptr
                && reopenedBoth != nullptr,
            "the reopened editor lost its chorus buttons");
    if (reopenedOne != nullptr && reopenedTwo != nullptr
        && reopenedBoth != nullptr)
        expect (reopenedBoth->getToggleState()
                    && ! reopenedOne->getToggleState()
                    && ! reopenedTwo->getToggleState(),
                "the chorus lamps do not follow their parameters when the "
                "window opens");
}

// I+II is encoded by two established automation parameters, but one panel
// press is still one state transition. A host can synchronously request state
// from the first parameter notification; that save must contain the complete
// old mode, never the transient single lamp between the two writes.
void testChorusButtonTransitionsAreAtomicForReentrantStateSaves()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr,
            "cannot test atomic chorus transitions without an editor");
    if (editor == nullptr)
        return;

    auto* chorusBoth = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "I+II"));
    expect (chorusBoth != nullptr && static_cast<bool> (chorusBoth->onClick),
            "the I+II key has no click action");
    if (chorusBoth == nullptr || ! chorusBoth->onClick)
        return;

    FirstParameterStateSaver entering;
    processor.addListener (&entering);
    chorusBoth->onClick();
    processor.removeListener (&entering);
    expect (entering.saved && ! entering.state.isEmpty(),
            "entering I+II produced no re-entrant state snapshot");
    expect (parameterValue (processor, parameters::chorusI) > 0.5f
                && parameterValue (processor, parameters::chorusII) > 0.5f,
            "entering I+II did not commit both contacts");

    if (! entering.state.isEmpty())
    {
        YouKnowAudioProcessor restored;
        restored.setStateInformation (entering.state.getData(),
                                      static_cast<int> (entering.state.getSize()));
        expect (parameterValue (restored, parameters::chorusI) < 0.5f
                    && parameterValue (restored, parameters::chorusII) < 0.5f,
                "a re-entrant save while entering I+II captured one contact");
    }

    FirstParameterStateSaver leaving;
    processor.addListener (&leaving);
    chorusBoth->onClick();
    processor.removeListener (&leaving);
    expect (leaving.saved && ! leaving.state.isEmpty(),
            "leaving I+II produced no re-entrant state snapshot");
    expect (parameterValue (processor, parameters::chorusI) < 0.5f
                && parameterValue (processor, parameters::chorusII) < 0.5f,
            "leaving I+II did not commit both contacts off");

    if (! leaving.state.isEmpty())
    {
        YouKnowAudioProcessor restored;
        restored.setStateInformation (leaving.state.getData(),
                                      static_cast<int> (leaving.state.getSize()));
        expect (parameterValue (restored, parameters::chorusI) > 0.5f
                    && parameterValue (restored, parameters::chorusII) > 0.5f,
                "a re-entrant save while leaving I+II captured one contact");
    }
}

// The assign pair is two automation parameters, but one panel press is one
// firmware transition. A host saving state from the first notification must
// receive the complete previous mode: the transient pair between the writes
// would otherwise canonicalise to Poly 1 or already read as the new mode.
void testPolyButtonTransitionsAreAtomicForReentrantStateSaves()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr,
            "cannot test atomic poly transitions without an editor");
    if (editor == nullptr)
        return;

    const auto pressExpecting = [&] (const char* buttonName,
                                     bool previousPoly1, bool previousPoly2,
                                     bool nextPoly1, bool nextPoly2)
    {
        auto* button = dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, buttonName));
        expect (button != nullptr && static_cast<bool> (button->onClick),
                std::string (buttonName) + " has no click action");
        if (button == nullptr || ! button->onClick)
            return;

        FirstParameterStateSaver saver;
        processor.addListener (&saver);
        button->onClick();
        processor.removeListener (&saver);
        expect (saver.saved && ! saver.state.isEmpty(),
                std::string (buttonName) + " produced no re-entrant state snapshot");
        expect ((parameterValue (processor, parameters::poly1) > 0.5f) == nextPoly1
                    && (parameterValue (processor, parameters::poly2) > 0.5f) == nextPoly2,
                std::string (buttonName) + " did not commit the new pair");
        if (saver.state.isEmpty())
            return;

        YouKnowAudioProcessor restored;
        restored.setStateInformation (saver.state.getData(),
                                      static_cast<int> (saver.state.getSize()));
        expect ((parameterValue (restored, parameters::poly1) > 0.5f) == previousPoly1
                    && (parameterValue (restored, parameters::poly2) > 0.5f) == previousPoly2,
                std::string ("a re-entrant save while pressing ") + buttonName
                    + " did not capture the complete previous mode");
    };

    // Poly 1 is the cold-start mode; each press then leaves the mode the next
    // one must find intact in its snapshot.
    pressExpecting ("POLY 2", true, false, false, true);
    pressExpecting ("POLY 1", false, true, true, false);
    pressExpecting ("UNISON", true, false, true, true);
    pressExpecting ("POLY 2", true, true, false, true);
}

// The programmer row is one row of equal hardware cells. The shared renderer
// derives label, lamp and key geometry from those bounds, so matching cells
// guarantee one aligned key-face row.
void testProgrammerRowKeysShareOneKeyFace()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test the programmer row without an editor");
    if (editor == nullptr)
        return;

    editor->setSize (panel::defaultEditorWidth, panel::defaultEditorHeight);

    static constexpr const char* rowKeys[] {
        "POLY 1", "POLY 2", "UNISON", "Group A", "Group B",
        "Bank 1", "Bank 8", "Patch 1", "Patch 8",
        "Manual mode", "About YouKnow", "Save patch file", "Quick start",
        "Load patch file",
    };

    juce::Rectangle<int> rowArea;
    for (const char* name : rowKeys)
    {
        auto* key = dynamic_cast<juce::Button*> (
            findDescendantNamed (*editor, name));
        expect (key != nullptr,
                std::string ("the programmer row is missing ") + name);
        if (key == nullptr)
            continue;

        if (key->getName() == "About YouKnow" || key->getName() == "Quick start")
            expect (key->isEnabled() && static_cast<bool> (key->onClick),
                    key->getName().toStdString() + " has no working action");

        const auto area = editor->getLocalArea (key, key->getLocalBounds());
        if (rowArea.isEmpty())
            rowArea = area;
        else
            expect (area.getY() == rowArea.getY()
                        && area.getHeight() == rowArea.getHeight(),
                    std::string (name)
                        + " does not share the programmer row's cell");

    }
}

// Any key release reaches the lever, not only the one that started the gesture,
// and it does not say which key moved. Springing both axes to zero there
// dropped a held pitch bend the moment the player let go of the modulation key.
void testPerformanceLeverKeepsTheAxisStillHeld()
{
    using Lever = YouKnowPerformanceLever;
    const auto axes = [] (bool left, bool right, bool up, bool down = false)
    {
        return Lever::axesForHeldKeys (left, right, up, down);
    };

    expect (axes (false, false, false).bend == 0.0f
                && axes (false, false, false).modulation == 0.0f,
            "the lever does not rest when no arrow key is held");
    expect (axes (false, true, false).bend == 1.0f,
            "holding Right does not bend up");
    expect (std::abs (axes (true, false, false).bend + 1.0f) < 1.0e-6f,
            "holding Left does not bend down");
    // The defect: Right still held, Up just released.
    expect (axes (false, true, false).bend == 1.0f
                && axes (false, true, false).modulation == 0.0f,
            "releasing modulation collapsed a pitch bend that is still held");
    // And the other way round.
    expect (axes (false, false, true).modulation == 1.0f
                && axes (false, false, true).bend == 0.0f,
            "releasing a bend collapsed modulation that is still held");
    expect (axes (false, true, true).bend == 1.0f
                && axes (false, true, true).modulation == 1.0f,
            "the lever cannot hold both axes at once");
    // Pressing against oneself is a lever at rest, not a fight over the sign.
    expect (axes (true, true, false).bend == 0.0f,
            "holding both horizontal keys does not rest the lever");
    expect (axes (true, true, true).modulation == 1.0f,
            "opposing bend keys also cancelled modulation");
    // Down releases modulation, so holding it keeps modulation released even
    // while Up is still down: a bend key going up must not hand it back.
    expect (axes (false, false, true, true).modulation == 0.0f,
            "a held Down key did not keep modulation released");
    expect (axes (false, true, true, true).bend == 1.0f
                && axes (false, true, true, true).modulation == 0.0f,
            "a held Down key stopped working when a bend key was held too");
    expect (axes (false, false, false, true).modulation == 0.0f
                && axes (false, false, false, true).bend == 0.0f,
            "Down alone is not a lever at rest");
}

void testPolyButtonsKeepAValidFirmwareLatch()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "cannot test POLY buttons without an editor");
    if (editor == nullptr)
        return;

    auto* poly1 = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "POLY 1"));
    auto* poly2 = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "POLY 2"));
    expect (poly1 != nullptr && poly2 != nullptr,
            "the editor's two POLY buttons were not found");
    if (poly1 == nullptr || poly2 == nullptr)
        return;

    const auto previousModifiers = juce::ModifierKeys::currentModifiers;
    juce::ModifierKeys::currentModifiers = {};

    expect (! poly1->getClickingTogglesState()
                && ! poly2->getClickingTogglesState(),
            "POLY contacts are still modelled as self-toggling latches");
    expect (poly1->getToggleState() && ! poly2->getToggleState(),
            "the POLY latch did not start in Poly 1");

    // Re-pressing the selected contact cannot extinguish its lamp.
    poly1->onClick();
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) < 0.5f,
            "re-pressing Poly 1 created the impossible both-off state");

    // An ordinary press of the other physical contact selects that single
    // assign mode. It is not a shortcut for holding two contacts at once.
    poly2->onClick();
    expect (parameterValue (processor, parameters::poly1) < 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "an ordinary Poly 2 press did not select Poly 2 alone");

    // Shift-click is the editor's explicit way to hold both momentary panel
    // contacts simultaneously, which is the owner's-manual Solo Unison
    // gesture. The modifier is global JUCE input state, so restore it below.
    juce::ModifierKeys::currentModifiers =
        juce::ModifierKeys (juce::ModifierKeys::shiftModifier);
    poly1->onClick();
    expect (parameterValue (processor, parameters::poly1) > 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "Shift-clicking POLY did not select Solo Unison");
    expect (poly1->getToggleState() && poly2->getToggleState(),
            "Solo Unison did not light both original POLY lamps");

    const auto reassertSequence = processor.getKeyModeReassertSequenceForTest();
    poly1->onClick();
    expect (processor.getKeyModeReassertSequenceForTest() == reassertSequence + 1,
            "repeating the simultaneous POLY press did not reassert Unison");

    // From Unison, pressing one contact alone selects that single mode.
    juce::ModifierKeys::currentModifiers = {};
    poly2->onClick();
    expect (parameterValue (processor, parameters::poly1) < 0.5f
                && parameterValue (processor, parameters::poly2) > 0.5f,
            "pressing Poly 2 from Unison did not select Poly 2 alone");
    poly2->onClick();
    expect (parameterValue (processor, parameters::poly2) > 0.5f,
            "re-pressing Poly 2 extinguished the last assign lamp");

    juce::ModifierKeys::currentModifiers = previousModifiers;
}

// The two processing-cost selectors are the only ComboBoxes on the deck, so
// the utility-knob sweep below never reaches them. They share one aligned row
// with Unit Character and Aging inside MODEL, and none may crowd another.
void checkProcessingSelectorLayout (juce::AudioProcessorEditor& editor,
                                    bool atSupportedMinimum)
{
    const auto context = std::string (atSupportedMinimum ? "minimum-size "
                                                         : "default-size ");
    struct Selector { const char* boxName; const char* caption; };
    constexpr auto selectors = std::to_array<Selector> ({
        { "Quality",    "QUALITY" },
        { "VCF Solver", "VCF SOLVER" },
    });

    const auto editorBounds = editor.getLocalBounds();
    auto* character = findDescendantNamed (editor, "Unit Character");
    const auto characterArea = character != nullptr
        ? editor.getLocalArea (character, character->getLocalBounds())
        : juce::Rectangle<int>();
    auto* aging = findDescendantNamed (editor, "Aging");
    const auto agingArea = aging != nullptr
        ? editor.getLocalArea (aging, aging->getLocalBounds())
        : juce::Rectangle<int>();

    std::array<juce::Rectangle<int>, selectors.size()> cells {};
    for (std::size_t index = 0; index < selectors.size(); ++index)
    {
        const auto& selector = selectors[index];
        auto* box = dynamic_cast<juce::ComboBox*> (
            findDescendantNamed (editor, selector.boxName));
        auto* caption = findDescendantLabelWithText (editor, selector.caption);
        expect (box != nullptr,
                context + selector.boxName + " selector is missing");
        expect (caption != nullptr,
                context + selector.boxName + " caption is missing");
        if (box == nullptr || caption == nullptr)
            continue;

        const auto boxArea = editor.getLocalArea (box, box->getLocalBounds());
        const auto captionArea = editor.getLocalArea (
            caption, caption->getLocalBounds());
        expect (! boxArea.isEmpty() && ! captionArea.isEmpty(),
                context + selector.boxName + " has empty bounds");
        expect (editorBounds.contains (boxArea)
                    && editorBounds.contains (captionArea),
                context + selector.boxName + " extends outside the editor");
        expect (! boxArea.intersects (captionArea),
                context + selector.boxName + " overlaps its caption");
        if (! characterArea.isEmpty())
            expect (! boxArea.intersects (characterArea)
                        && ! captionArea.intersects (characterArea),
                    context + selector.boxName
                        + " overlaps the Unit Character knob");
        if (! agingArea.isEmpty())
            expect (! boxArea.intersects (agingArea)
                        && ! captionArea.intersects (agingArea),
                    context + selector.boxName + " overlaps the Aging knob");
        if (! characterArea.isEmpty())
            expect (std::abs (boxArea.toFloat().getCentreY()
                             - characterArea.toFloat().getCentreY()) <= 1.5f,
                    context + selector.boxName
                        + " is not vertically centred on the MODEL control row");

        cells[index] = boxArea.getUnion (captionArea);
        for (std::size_t previous = 0; previous < index; ++previous)
            expect (! cells[index].intersects (cells[previous]),
                    context + selector.boxName
                        + " overlaps another processing selector");

        expect (caption->getFont().getHeight()
                    >= (atSupportedMinimum ? 10.5f : 12.0f) - 0.05f,
                context + selector.boxName
                    + " caption is below the readable font floor");
        expect (labelTextFitsAtItsDeclaredSize (*caption),
                context + selector.boxName
                    + " caption relies on ellipsis or compressed lettering");

        // The child label is what actually paints the current selection. Its
        // font and bounds can differ from the look-and-feel's nominal budget.
        auto* selectedLabel = findDescendantLabelWithText (*box, box->getText());
        expect (selectedLabel != nullptr,
                context + selector.boxName + " has no selected-entry label");
        if (selectedLabel != nullptr)
            expect (selectedLabel->isVisible()
                        && static_cast<float> (selectedLabel->getHeight())
                               >= selectedLabel->getFont().getHeight()
                        && realTextWidth (selectedLabel->getFont(), selectedLabel->getText())
                               <= static_cast<float> (selectedLabel->getWidth()),
                    context + selector.boxName + " selected text \""
                        + selectedLabel->getText().toStdString()
                        + "\" is clipped in its actual label");

        // Every menu entry must fit the actual closed-box label, including
        // its left padding and the reserved arrow area.
        const auto& lookAndFeel = box->getLookAndFeel();
        const auto boxFont = const_cast<juce::LookAndFeel&> (lookAndFeel)
                                 .getComboBoxFont (*box);
        const float textWidth = selectedLabel != nullptr
            ? static_cast<float> (selectedLabel->getWidth()) : 0.0f;
        for (int item = 0; item < box->getNumItems(); ++item)
        {
            const auto entry = box->getItemText (item);
            expect (realTextWidth (boxFont, entry) <= textWidth,
                    context + selector.boxName + " entry \""
                        + entry.toStdString()
                        + "\" does not fit its closed selector");
        }
    }
}

void checkUtilityKnobLayout (juce::AudioProcessorEditor& editor,
                             bool atSupportedMinimum)
{
    struct UtilityExpectation
    {
        const char* sliderName;
        const char* caption;
    };
    constexpr auto expected = std::to_array<UtilityExpectation> ({
        { "Transpose",      "AMOUNT" },
        { "Master tune",    "TUNE" },
        { "Velocity",       "VELOCITY" },
        { "Unit Character", "CHARACTER" },
        { "Aging",          "AGING" },
        { "Chorus noise",   "HISS" },
        { "Polyphony",      "VOICES" },
        { "Aftertouch VCF", "AT VCF" },
        { "Aftertouch VCA", "AT VCA" },
        { "Aftertouch LFO", "AT LFO" },
        { "Velocity VCF",   "VEL VCF" },
        { "Velocity PWM",   "VEL PWM" },
        { "Unison Spread",  "SPREAD" },
    });

    std::array<juce::Rectangle<int>, expected.size()> occupiedAreas {};
    const auto editorBounds = editor.getLocalBounds();

    for (std::size_t index = 0; index < expected.size(); ++index)
    {
        const auto& item = expected[index];
        auto* slider = dynamic_cast<juce::Slider*> (
            findDescendantNamed (editor, item.sliderName));
        auto* caption = findDescendantLabelWithText (editor, item.caption);
        const auto context = std::string (atSupportedMinimum ? "minimum-size "
                                                             : "default-size ")
                           + item.sliderName;

        expect (slider != nullptr, context + " utility knob is missing");
        expect (caption != nullptr, context + " utility caption is missing");
        if (slider == nullptr || caption == nullptr)
            continue;

        expect (isRotaryStyle (slider->getSliderStyle()),
                context + " still uses a linear slider");

        const auto sliderArea = editor.getLocalArea (
            slider, slider->getLocalBounds());
        const auto captionArea = editor.getLocalArea (
            caption, caption->getLocalBounds());
        expect (! sliderArea.isEmpty(), context + " knob has empty bounds");
        expect (! captionArea.isEmpty(), context + " caption has empty bounds");
        expect (editorBounds.contains (sliderArea),
                context + " knob extends outside the editor");
        expect (editorBounds.contains (captionArea),
                context + " caption extends outside the editor");
        expect (! sliderArea.intersects (captionArea),
                context + " knob overlaps its caption");
        expect (std::abs (sliderArea.getCentreX() - captionArea.getCentreX()) <= 1,
                context + " caption is not centred over its knob");

        occupiedAreas[index] = sliderArea.getUnion (captionArea);
        for (std::size_t previous = 0; previous < index; ++previous)
            expect (! occupiedAreas[index].intersects (occupiedAreas[previous]),
                    context + " cell overlaps another utility control");

        const float minimumFontHeight = atSupportedMinimum ? 10.5f : 12.0f;
        expect (caption->getFont().getHeight() >= minimumFontHeight - 0.05f,
                context + " caption is below the readable font floor");
        expect (labelTextFitsAtItsDeclaredSize (*caption),
                context + " caption relies on ellipsis or compressed lettering");

        // Popup-only knobs have no persistent value label to truncate. When a
        // text box is present, exercise the longest signed Master Tune value
        // and prove the real font fits the real box instead of trusting a
        // screenshot or JUCE's silent fitted-text compression.
        if (std::strcmp (item.sliderName, "Master tune") == 0
            && slider->getTextBoxPosition() != juce::Slider::NoTextBox)
        {
            auto* valueLabel = findSliderTextBox (*slider);
            expect (valueLabel != nullptr,
                    context + " declares a value box but did not create one");
            if (valueLabel != nullptr)
            {
                const double previousValue = slider->getValue();
                slider->setValue (-50.0, juce::dontSendNotification);
                const auto expectedText = slider->getTextFromValue (-50.0);
                expect (valueLabel->getText() == expectedText,
                        context + " Master tune value display is incomplete");
                expect (realTextWidth (valueLabel->getFont(), expectedText)
                            <= static_cast<float> (valueLabel->getWidth()),
                        context + " Master tune value is wider than its text box");
                expect (valueLabel->getHeight()
                            >= juce::roundToInt (valueLabel->getFont().getHeight()),
                        context + " Master tune value is vertically clipped");
                slider->setValue (previousValue, juce::dontSendNotification);
            }
        }
    }

    const float layoutScale = juce::jmin (
        static_cast<float> (editor.getWidth()) / panel::panelWidth(),
        static_cast<float> (editor.getHeight()) / panel::editorHeight);
    const int extensionPadding = juce::jmax (
        1, static_cast<int> (std::floor (
               panel::extensionControlPadding * layoutScale)));
    const auto checkInsideZone = [&] (const char* componentName, float x,
                                      float width, const char* zoneName)
    {
        auto* component = findDescendantNamed (editor, componentName);
        expect (component != nullptr,
                std::string (zoneName) + " zone is missing " + componentName);
        if (component == nullptr)
            return;

        const auto area = editor.getLocalArea (component,
                                               component->getLocalBounds());
        const auto zone = juce::Rectangle<float> (
            x * layoutScale, panel::extensionDeckTop * layoutScale,
            width * layoutScale,
            panel::extensionDeckHeight * layoutScale).toNearestInt();
        expect (zone.reduced (extensionPadding).contains (area),
                std::string (componentName) + " is no longer inside the "
                    + zoneName + " extension zone with sufficient padding");
    };

    checkInsideZone ("Unit Character", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Unit Character label", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Aging", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Aging label", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Quality", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Quality label", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("VCF Solver", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("VCF Solver label", panel::modelZoneX,
                     panel::modelZoneWidth, "Model");
    checkInsideZone ("Polyphony", panel::voiceZoneX,
                     panel::voiceZoneWidth, "Voice");
    checkInsideZone ("Polyphony label", panel::voiceZoneX,
                     panel::voiceZoneWidth, "Voice");
    checkInsideZone ("Velocity", panel::voiceZoneX,
                     panel::voiceZoneWidth, "Voice");
    checkInsideZone ("Velocity label", panel::voiceZoneX,
                     panel::voiceZoneWidth, "Voice");
    for (const char* name : { "Aftertouch VCF", "Aftertouch VCF label",
                              "Aftertouch VCA", "Aftertouch VCA label",
                              "Aftertouch LFO", "Aftertouch LFO label",
                              "Velocity VCF",   "Velocity VCF label",
                              "Velocity PWM",   "Velocity PWM label",
                              "Unison Spread",  "Unison Spread label" })
        checkInsideZone (name, panel::voiceZoneX,
                         panel::voiceZoneWidth, "Voice");
    checkInsideZone ("Key transpose", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Transpose", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Transpose label", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Master tune", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Master tune label", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Unison Phase", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Unison Phase label", panel::pitchZoneX,
                     panel::pitchZoneWidth, "Pitch");
    checkInsideZone ("Status display", panel::monitorZoneX,
                     panel::monitorZoneWidth, "Monitor");
    checkInsideZone ("Output Trim", panel::monitorZoneX,
                     panel::monitorZoneWidth, "Monitor");
    checkInsideZone ("Output Trim label", panel::monitorZoneX,
                     panel::monitorZoneWidth, "Monitor");
    checkInsideZone ("Chorus Mono", panel::monitorZoneX,
                     panel::monitorZoneWidth, "Monitor");
    checkInsideZone ("Chorus Mono label", panel::monitorZoneX,
                     panel::monitorZoneWidth, "Monitor");
    checkInsideZone ("PANIC", panel::operationsBarX,
                     panel::operationsGroupSplitX - panel::operationsBarX,
                     "Session");
    checkInsideZone ("INIT", panel::operationsBarX,
                     panel::operationsGroupSplitX - panel::operationsBarX,
                     "Session");
    checkInsideZone ("Output connections", panel::operationsBarX,
                     panel::operationsGroupSplitX - panel::operationsBarX,
                     "Session");
    checkInsideZone ("Performance timing", panel::operationsBarX,
                     panel::operationsGroupSplitX - panel::operationsBarX,
                     "Session");
    checkInsideZone ("DRIFT 1%", panel::operationsGroupSplitX,
                     panel::operationsBarX + panel::operationsBarWidth
                         - panel::operationsGroupSplitX,
                     "Variation");
    checkInsideZone ("VARY 10%", panel::operationsGroupSplitX,
                     panel::operationsBarX + panel::operationsBarWidth
                         - panel::operationsGroupSplitX,
                     "Variation");
    checkInsideZone ("MORPH 50%", panel::operationsGroupSplitX,
                     panel::operationsBarX + panel::operationsBarWidth
                         - panel::operationsGroupSplitX,
                     "Variation");

    struct CompactLegend
    {
        const char* componentName;
        const char* displayText;
    };
    const auto expectCompactLegendFits = [&] (const juce::TextButton& button,
                                               const CompactLegend& legend)
    {
        // Measured with the panel's own compact-key budget, which is what the
        // look and feel draws with, rather than with a second copy of the
        // formula that could drift away from it.
        const float height = static_cast<float> (button.getHeight());
        const float fontHeight = panel::compactLegendPointSize (
            height, panel::editorScaleFor (editor.getWidth(), editor.getHeight()));
        const float textWidth = panel::compactLegendWidth (
            static_cast<float> (button.getWidth()), height, true,
            panel::editorScaleFor (editor.getWidth(), editor.getHeight()));
        const auto font = juce::Font (
            juce::FontOptions (fontHeight, juce::Font::bold));
        expect (realTextWidth (font, legend.displayText) <= textWidth + 0.1f,
                std::string (atSupportedMinimum ? "minimum-size "
                                                : "default-size ")
                    + legend.componentName + " compact legend is clipped");
    };

    const auto expectVerticalStack = [&] (const auto& legends,
                                           const char* groupName)
    {
        juce::Rectangle<int> previousAction;
        for (const auto& legend : legends)
        {
            auto* button = dynamic_cast<juce::TextButton*> (
                findDescendantNamed (editor, legend.componentName));
            if (button == nullptr)
                continue;

            const auto area = editor.getLocalArea (button,
                                                   button->getLocalBounds());
            if (! previousAction.isEmpty())
            {
                expect (area.getY() - previousAction.getBottom()
                            >= extensionPadding,
                        std::string (legend.componentName)
                            + " is too close to the preceding action");
                expect (std::abs (area.getX() - previousAction.getX()) <= 1
                            && std::abs (area.getRight()
                                         - previousAction.getRight()) <= 1,
                        std::string (groupName)
                            + " actions no longer share one vertical axis");
            }
            previousAction = area;

            expectCompactLegendFits (*button, legend);
        }
    };
    constexpr auto sessionLegends = std::to_array<CompactLegend> ({
        { "PANIC", "PANIC" }, { "INIT", "INIT" },
        { "Output connections", "OUTPUT..." },
        { "Performance timing", "TIMING..." },
    });
    constexpr auto variationLegends = std::to_array<CompactLegend> ({
        { "DRIFT 1%", "1%" }, { "VARY 10%", "10%" },
        { "MORPH 50%", "50%" },
    });
    expectVerticalStack (sessionLegends, "Session");
    expectVerticalStack (variationLegends, "Variation");

    constexpr auto presetLegends = std::to_array<CompactLegend> ({
        { "Reload patch", "RELOAD" },
        { "Load custom patch", "LOAD .SYX" },
        { "Save custom patch", "SAVE .SYX" },
    });
    for (const auto& legend : presetLegends)
    {
        auto* button = dynamic_cast<juce::TextButton*> (
            findDescendantNamed (editor, legend.componentName));
        expect (button != nullptr,
                std::string ("missing compact button ") + legend.componentName);
        if (button != nullptr)
            expectCompactLegendFits (*button, legend);
    }

    const auto checkInsideSection = [&] (const char* componentName,
                                          int sectionIndex,
                                          const char* sectionName)
    {
        auto* component = findDescendantNamed (editor, componentName);
        expect (component != nullptr,
                std::string (sectionName) + " section is missing "
                    + componentName);
        if (component == nullptr)
            return;

        const auto& section = panel::sections()[static_cast<std::size_t> (
            sectionIndex)];
        const auto sectionArea = juce::Rectangle<float> (
            section.x * layoutScale, section.y * layoutScale,
            section.width * layoutScale,
            section.height * layoutScale).toNearestInt();
        const auto componentArea = editor.getLocalArea (
            component, component->getLocalBounds());
        expect (sectionArea.contains (componentArea),
                std::string (componentName) + " is no longer inside the "
                    + sectionName + " section");
    };
    checkInsideSection ("UNISON", 1, "Voice Mode");
    checkInsideSection ("I+II", 8, "Chorus");
    checkInsideSection ("Chorus noise", 8, "Chorus");
    checkInsideSection ("Chorus noise label", 8, "Chorus");

    const auto componentArea = [&] (juce::Component* component)
    {
        return editor.getLocalArea (component, component->getLocalBounds());
    };
    auto* unison = findDescendantNamed (editor, "UNISON");
    auto* poly1 = findDescendantNamed (editor, "POLY 1");
    auto* poly2 = findDescendantNamed (editor, "POLY 2");
    expect (unison != nullptr && poly1 != nullptr && poly2 != nullptr,
            "Voice Mode is missing a POLY or UNISON key");
    if (unison != nullptr && poly1 != nullptr && poly2 != nullptr)
    {
        const auto unisonArea = componentArea (unison);
        expect (! unisonArea.intersects (componentArea (poly1))
                    && ! unisonArea.intersects (componentArea (poly2)),
                "UNISON overlaps an original Voice Mode key");
    }

    auto* hiss = findDescendantNamed (editor, "Chorus noise");
    auto* hissLabel = findDescendantNamed (editor, "Chorus noise label");
    auto* chorusOff = findDescendantNamed (editor, "OFF");
    auto* chorusI = findDescendantNamed (editor, "I");
    auto* chorusII = findDescendantNamed (editor, "II");
    auto* chorusBoth = findDescendantNamed (editor, "I+II");
    expect (hiss != nullptr && hissLabel != nullptr && chorusOff != nullptr
                && chorusI != nullptr && chorusII != nullptr
                && chorusBoth != nullptr,
            "Chorus is missing HISS or an OFF/I/II/I+II key");
    if (hiss != nullptr && hissLabel != nullptr && chorusOff != nullptr
        && chorusI != nullptr && chorusII != nullptr && chorusBoth != nullptr)
    {
        for (auto* chorusKey : { chorusOff, chorusI, chorusII, chorusBoth })
            expect (! componentArea (hiss).intersects (componentArea (chorusKey))
                        && ! componentArea (hissLabel).intersects (
                            componentArea (chorusKey)),
                    "HISS overlaps an original Chorus key");
    }

    auto* keyTranspose = dynamic_cast<juce::Button*> (
        findDescendantNamed (editor, "Key transpose"));
    auto* transpose = dynamic_cast<juce::Slider*> (
        findDescendantNamed (editor, "Transpose"));
    expect (keyTranspose != nullptr && transpose != nullptr,
            "the pitch extension zone is missing its transpose pair");
    if (keyTranspose != nullptr && transpose != nullptr)
    {
        const auto keyArea = editor.getLocalArea (
            keyTranspose, keyTranspose->getLocalBounds());
        const auto knobArea = editor.getLocalArea (
            transpose, transpose->getLocalBounds());
        const auto pitchArea = juce::Rectangle<float> (
            panel::pitchZoneX * layoutScale,
            panel::extensionDeckTop * layoutScale,
            panel::pitchZoneWidth * layoutScale,
            panel::extensionDeckHeight * layoutScale).toNearestInt();
        expect (pitchArea.contains (keyArea),
                "Key transpose is no longer inside the pitch extension zone");
        expect (keyArea.getRight() <= knobArea.getX()
                    && ! keyArea.intersects (knobArea),
                "Key transpose is no longer beside the TRANSPOSE knob");
    }
}

template <std::size_t Size>
double namedGroupFootprint (juce::AudioProcessorEditor& editor,
                            const std::array<const char*, Size>& componentNames,
                            const char* groupName)
{
    juce::Rectangle<int> footprint;
    bool foundAny = false;
    for (const auto* name : componentNames)
    {
        auto* component = findDescendantNamed (editor, name);
        expect (component != nullptr,
                std::string (groupName) + " is missing " + name);
        if (component == nullptr)
            continue;

        const auto area = editor.getLocalArea (component,
                                               component->getLocalBounds());
        expect (! area.isEmpty(),
                std::string (groupName) + " has empty geometry for " + name);
        if (area.isEmpty())
            continue;

        footprint = foundAny ? footprint.getUnion (area) : area;
        foundAny = true;
    }

    expect (foundAny, std::string (groupName) + " has no measurable footprint");
    return foundAny ? static_cast<double> (footprint.getWidth())
                            * static_cast<double> (footprint.getHeight())
                    : 0.0;
}

void checkSynthesisSectionsDominateUtilities (
    juce::AudioProcessorEditor& editor)
{
    // Measure each separated utility family independently. Taking one union of
    // spatially aligned controls would count the intentional whitespace between
    // MODEL and the session actions as occupied control area.
    constexpr auto modelControls = std::to_array<const char*> ({
        "Unit Character", "Unit Character label",
        "Quality", "Quality label"
    });
    constexpr auto operations = std::to_array<const char*> ({
        "PANIC", "DRIFT 1%", "VARY 10%", "MORPH 50%", "INIT"
    });
    const double utilityAndSystemArea =
        namedGroupFootprint (editor, modelControls, "Model controls")
        + namedGroupFootprint (editor, operations, "Operations");

    const double scale = std::min (
        static_cast<double> (editor.getWidth())
            / static_cast<double> (panel::panelWidth()),
        static_cast<double> (editor.getHeight())
            / static_cast<double> (panel::editorHeight));
    double synthesisArea = 0.0;
    for (const auto& section : panel::sections())
        synthesisArea += static_cast<double> (section.width)
                       * static_cast<double> (section.height) * scale * scale;

    expect (utilityAndSystemArea > 0.0,
            "the utility/system footprint could not be measured");
    // Three-to-one is visibly synthesis-first while retaining generous room
    // for readable utility labels.
    constexpr double minimumDominance = 3.0;
    expect (synthesisArea > utilityAndSystemArea * minimumDominance,
            "synthesis sections no longer dominate the console area (ratio "
                + std::to_string (utilityAndSystemArea > 0.0
                                      ? synthesisArea / utilityAndSystemArea
                                      : 0.0)
                + ")");
}

void testPatchExportProtectsTheResolvedFilename()
{
    YouKnowAudioProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> owner (processor.createEditor());
    auto* editor = dynamic_cast<YouKnowAudioProcessorEditor*> (owner.get());
    expect (editor != nullptr, "patch export requires the product editor");
    if (editor == nullptr)
        return;

    const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("YouKnow-export-test-" + juce::Uuid().toString());
    struct Cleanup
    {
        juce::File directory;
        ~Cleanup() { directory.deleteRecursively(); }
    } cleanup { directory };
    expect (directory.createDirectory().wasOk(), "cannot create patch-export fixture");
    if (! directory.isDirectory())
        return;

    const auto selected = directory.getChildFile ("Customer tone");
    const auto existing = selected.withFileExtension ("syx");
    constexpr auto original = "Existing customer patch must survive";
    expect (existing.replaceWithText (original), "cannot create existing-patch fixture");

    // A chooser's confirmation for "Customer tone" did not authorize
    // replacing "Customer tone.syx". Exercise the actual file-writing path.
    YouKnowEditorFileTestAccess::exportSelection (*editor, selected);
    expect (existing.loadFileAsString() == original,
            "adding .syx silently replaced a different existing patch");
    expect (! selected.exists(), "patch export wrote an extensionless file");

    const auto expected = processor.currentPatchAsSysEx (processor.sysExMidiChannel());
    const auto isExpectedPatch = [&] (const juce::File& file)
    {
        juce::MemoryBlock bytes;
        return file.loadFileAsData (bytes)
            && bytes.getSize() == static_cast<std::size_t> (expected.getRawDataSize())
            && std::memcmp (bytes.getData(), expected.getRawData(), bytes.getSize()) == 0;
    };
    const auto fresh = directory.getChildFile ("New tone");
    YouKnowEditorFileTestAccess::exportSelection (*editor, fresh);
    expect (! fresh.exists() && isExpectedPatch (fresh.withFileExtension ("syx")),
            "a new extensionless selection did not save a complete .syx patch");

    // An explicit selected .syx path has already passed the chooser's
    // overwrite confirmation and must remain replaceable.
    YouKnowEditorFileTestAccess::exportSelection (*editor, existing);
    expect (isExpectedPatch (existing), "explicit patch replacement no longer works");
    YouKnowEditorFileTestAccess::exportSelection (*editor, {});
    expect (isExpectedPatch (existing), "cancelling Save changed an existing patch");
}

void testEditorBuildsAndRenders()
{
    YouKnowAudioProcessor processor;
    processor.setPlayConfigDetails (0, 2, sampleRate, blockSize);
    processor.prepareToPlay (sampleRate, blockSize);

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    expect (editor != nullptr, "the processor produced no editor");
    if (editor == nullptr)
        return;

    const auto snapshotPath =
        juce::SystemStats::getEnvironmentVariable ("YOUKNOW_EDITOR_SNAPSHOT", {});
    const auto saveSnapshot = [&snapshotPath] (const juce::Image& snapshot,
                                               const char* suffix)
    {
        if (snapshotPath.isEmpty())
            return;

        const juce::File requestedFile { snapshotPath };
        const auto snapshotFile = suffix[0] == '\0' ? requestedFile
            : requestedFile.getSiblingFile (
                requestedFile.getFileNameWithoutExtension() + suffix + ".png");
        snapshotFile.getParentDirectory().createDirectory();
        juce::FileOutputStream output { snapshotFile };
        juce::PNGImageFormat png;
        const bool prepared = output.openedOk() && output.setPosition (0)
                           && output.truncate();
        const bool wrote = prepared && png.writeImageToStream (snapshot, output);
        output.flush();
        expect (wrote, "could not write editor snapshot "
                           + snapshotFile.getFullPathName().toStdString());
    };

    expect (findDescendantNamed (*editor, "Unit Character") != nullptr,
            "the editor still presents the compatibility profile as Calibration");

    auto* playableKeyboard = dynamic_cast<juce::MidiKeyboardComponent*> (
        findDescendantNamed (*editor, "Playable keyboard"));
    auto* performanceLever = dynamic_cast<YouKnowPerformanceLever*> (
        findDescendantNamed (*editor, "Pitch and modulation lever"));
    auto* contextHelp = dynamic_cast<YouKnowContextHelp*> (
        findDescendantNamed (*editor, "Context help"));
    auto* transpose = dynamic_cast<juce::Slider*> (
        findDescendantNamed (*editor, "Transpose"));
    auto* character = dynamic_cast<juce::Slider*> (
        findDescendantNamed (*editor, "Unit Character"));
    auto* patchSelector = dynamic_cast<juce::ComboBox*> (
        findDescendantNamed (*editor, "Patch selector"));
    auto* customPatchLoad = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "Load custom patch"));
    auto* customPatchSave = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "Save custom patch"));
    auto* firstBankKey = dynamic_cast<juce::Button*> (
        findDescendantNamed (*editor, "Bank 1"));
    auto* logoLabel = findDescendantLabelWithText (*editor, "YouKnow");
    auto* makerLabel = findDescendantLabelWithText (*editor, "by Protocodus");
    const auto checkPresetToolbarLayout = [&editor]
    {
        const int minimumGap = juce::roundToInt (
            6.0f * panel::editorScaleFor (editor->getWidth(), editor->getHeight()));
        juce::Rectangle<int> previousArea;
        for (const auto* name : { "Patch label", "Previous patch", "Next patch",
                                  "Reload patch", "Patch selector", "Program state",
                                  "Load custom patch", "Save custom patch" })
        {
            auto* component = findDescendantNamed (*editor, name);
            expect (component != nullptr,
                    std::string ("the preset toolbar is missing ") + name);
            if (component == nullptr)
                continue;
            const auto area = editor->getLocalArea (component, component->getLocalBounds());
            expect (component->isVisible() && ! area.isEmpty()
                        && editor->getLocalBounds().contains (area)
                        && (previousArea.isEmpty()
                            || (area.getX() - previousArea.getRight() >= minimumGap
                                && std::abs (area.getCentreY()
                                             - previousArea.getCentreY()) <= 1)),
                    std::string (name)
                        + " lost the preset toolbar's spacing or centre alignment at "
                        + std::to_string (editor->getWidth()) + "px");
            previousArea = area;
        }
    };
    expect (playableKeyboard != nullptr,
            "the editor has no playable keyboard to range-check");
    expect (performanceLever != nullptr,
            "the editor has no pitch/mod performance control");
    expect (contextHelp != nullptr,
            "the editor has no fixed help display");
    expect (patchSelector != nullptr && firstBankKey != nullptr,
            "the host preset rail cannot align to the bank keys");
    expect (customPatchLoad != nullptr && customPatchSave != nullptr,
            "the preset rail does not expose custom patch load/save actions");
    expect (makerLabel != nullptr,
            "the independent maker credit is missing from the identity field");
    expect (logoLabel != nullptr,
            "the product wordmark is missing from the identity field");
    if (playableKeyboard != nullptr)
    {
        expect (playableKeyboard->getRangeStart()
                    == panel::keyboardLowestMidiNote
                    && playableKeyboard->getRangeEnd()
                    == panel::keyboardHighestMidiNote,
                "the on-screen keyboard is not the JUNO's 61-key C2-C7 span");
        expect (playableKeyboard->getLowestVisibleKey()
                    == panel::keyboardLowestMidiNote,
                "the on-screen keyboard does not begin on the physical low C");
    }

    // The layout grid is deliberately wider than the opening window: controls
    // retain their spacing model while the default leaves room for window
    // chrome in a 1440-wide host.
    // Keep both dimensions named beside the resize limits so changing one
    // cannot silently distort the fixed panel aspect.
    const int expectedWidth = panel::defaultEditorWidth;
    const int expectedHeight = panel::defaultEditorHeight;
    expect (editor->getWidth() == expectedWidth
                && editor->getHeight() == expectedHeight,
            "the editor did not open at its default size");
    // This bound previously held the panel to a folded two-row console, at
    // 1.25-1.65. The composition is now one continuous control row in the
    // modelled instrument's own order, which is deliberately a wide, shallow
    // shape -- so the bound moves with the decision rather than outliving it.
    // It still has to be a bound: an unbounded aspect is how a panel drifts
    // into a letterbox nothing can be read on.
    const float defaultAspect = static_cast<float> (expectedWidth)
                              / static_cast<float> (expectedHeight);
    expect (defaultAspect >= 1.70f && defaultAspect <= 1.95f,
            "the single-row console is no longer the wide shape it is drawn for");
    expect (editor->isOpaque(), "the editor does not advertise an opaque surface");
    checkUtilityKnobLayout (*editor, false);
    checkProcessingSelectorLayout (*editor, false);
    checkSynthesisSectionsDominateUtilities (*editor);
    checkPresetToolbarLayout();
    if (logoLabel != nullptr)
        expect (labelTextFitsAtItsDeclaredSize (*logoLabel),
                "the YouKnow wordmark clips at the default editor size");
    if (makerLabel != nullptr)
        expect (makerLabel->getFont().getHeight() >= 16.0f,
                "the maker credit is too small at the default size");

    // Exercise the layout at both extremes as well as at its default size. Read
    // the supported minimum from the constrainer so raising the readability
    // floor cannot leave this test checking an obsolete, unsupported window.
    auto supportedMinimum = juce::Point<int> { 900, 380 };
    if (auto* constrainer = editor->getConstrainer())
        supportedMinimum = { constrainer->getMinimumWidth(),
                             constrainer->getMinimumHeight() };
    else
        expect (false, "the resizable editor has no bounds constrainer");

    for (auto size : { supportedMinimum,
                       juce::Point<int> { panel::maximumEditorWidth,
                                          panel::maximumEditorHeight } })
    {
        editor->setSize (size.x, size.y);
        editor->resized();
        if (logoLabel != nullptr)
            expect (labelTextFitsAtItsDeclaredSize (*logoLabel),
                    "the YouKnow wordmark clips at "
                        + std::to_string (size.x) + "x"
                        + std::to_string (size.y));
        checkUtilityKnobLayout (*editor, size == supportedMinimum);
        checkProcessingSelectorLayout (*editor, size == supportedMinimum);
        if (size == supportedMinimum)
        {
            if (makerLabel != nullptr)
                expect (makerLabel->getFont().getHeight() >= 14.0f,
                        "the maker credit is too small at the minimum size");
        }
        checkSynthesisSectionsDominateUtilities (*editor);
        checkPresetToolbarLayout();
        if (playableKeyboard != nullptr)
        {
            const auto keyboardArea = editor->getLocalArea (
                playableKeyboard, playableKeyboard->getLocalBounds());
            const float fittedKeyWidth =
                static_cast<float> (playableKeyboard->getWidth())
                / static_cast<float> (panel::keyboardWhiteKeyCount);
            expect (std::abs (playableKeyboard->getKeyWidth() - fittedKeyWidth)
                        < 1.0e-4f,
                    "the 61-key keyboard did not stay fitted after resize");
            expect (std::abs (
                        playableKeyboard->getRectangleForKey (
                            panel::keyboardLowestMidiNote).getX()) < 1.0f
                        && std::abs (
                            playableKeyboard->getRectangleForKey (
                                panel::keyboardHighestMidiNote).getRight()
                            - static_cast<float> (playableKeyboard->getWidth())) < 1.0f,
                    "the physical C2-C7 keybed left a blank or clipped edge");
            expect (fittedKeyWidth >= 24.0f,
                    "the squarer layout made the 61-key keybed impractically narrow");

            if (performanceLever != nullptr)
            {
                const auto leverArea = editor->getLocalArea (
                    performanceLever, performanceLever->getLocalBounds());
                expect (! leverArea.isEmpty() && editor->getLocalBounds().contains (leverArea),
                        "the pitch/mod lever escaped the editor");
                expect (leverArea.getRight() <= keyboardArea.getX()
                            && ! leverArea.intersects (keyboardArea),
                        "the pitch/mod lever overlaps the keybed");
            }
            if (contextHelp != nullptr)
            {
                const auto helpArea = editor->getLocalArea (
                    contextHelp, contextHelp->getLocalBounds());
                expect (! helpArea.isEmpty() && editor->getLocalBounds().contains (helpArea),
                        "the fixed help display escaped the editor");
                expect (helpArea.getY() >= keyboardArea.getBottom()
                            && ! helpArea.intersects (keyboardArea),
                        "the fixed help display is not below the keys");
                // Session actions now occupy the lower bay's otherwise empty
                // right side, leaving one uninterrupted help strip below.
                expect (helpArea.getWidth()
                            >= juce::roundToInt (
                                (panel::panelWidth()
                                 - 2.0f * panel::panelMargin)
                                * static_cast<float> (size.x)
                                / panel::panelWidth()),
                        "the help display no longer spans the full bottom strip");
            }
            if (transpose != nullptr)
            {
                const auto area = editor->getLocalArea (
                    transpose, transpose->getLocalBounds());
                expect (area.getY() >= keyboardArea.getBottom()
                            && ! area.intersects (keyboardArea),
                        "keyboard setup controls escaped the extension bay");
            }
            if (character != nullptr)
            {
                const auto area = editor->getLocalArea (
                    character, character->getLocalBounds());
                expect (area.getY() >= keyboardArea.getBottom()
                            && ! area.intersects (keyboardArea),
                        "Character Lab escaped the extension bay");
            }
            if (patchSelector != nullptr && firstBankKey != nullptr)
            {
                const auto presetArea = editor->getLocalArea (
                    patchSelector, patchSelector->getLocalBounds());
                const auto bankArea = editor->getLocalArea (
                    firstBankKey, firstBankKey->getLocalBounds());
                expect (presetArea.getY() >= bankArea.getBottom()
                            && presetArea.getBottom() <= keyboardArea.getY(),
                        "the host preset navigator is not between BANK and the keybed");
                expect (std::abs (presetArea.getX() - bankArea.getX()) <= 2,
                        "the host preset navigator is not aligned to BANK 1");
                if (customPatchLoad != nullptr && customPatchSave != nullptr)
                {
                    const auto customLoadArea = editor->getLocalArea (
                        customPatchLoad, customPatchLoad->getLocalBounds());
                    const auto customSaveArea = editor->getLocalArea (
                        customPatchSave, customPatchSave->getLocalBounds());
                    expect (customLoadArea.getY() == presetArea.getY()
                                && customSaveArea.getY() == presetArea.getY(),
                            "factory and custom patch controls no longer share one rail");
                    expect (presetArea.getRight() < customLoadArea.getX()
                                && customLoadArea.getRight() < customSaveArea.getX(),
                            "factory and custom patch controls overlap or lost their order");
                }
            }
        }
        const auto snapshot = renderEditorSnapshot (*editor);
        expect (snapshotHasDetail (snapshot),
                "the editor did not render at "
                    + juce::String (size.x).toStdString() + " wide");
        saveSnapshot (snapshot, size == supportedMinimum ? "-minimum" : "-maximum");
    }

    // Back to the default size, which is also the size the committed
    // documentation image is captured at below.
    editor->setSize (expectedWidth, expectedHeight);
    editor->resized();
    const auto snapshot = renderEditorSnapshot (*editor);
    expect (snapshotHasDetail (snapshot),
            "the editor rendered as a flat surface at its default size");

    saveSnapshot (snapshot, "");

    // Reopen an edited factory patch so the captured lamps and program status
    // reflect real processor state without relying on a timer or a host window.
    if (snapshotPath.isNotEmpty())
    {
        editor.reset();
        processor.setCurrentProgram (3);
        setParameterValue (processor, parameters::cutoff, 0.137f);
        processor.setChorusModeFromUi (ChorusMode::OneTwo);
        editor.reset (processor.createEditor());
        expect (editor != nullptr, "cannot capture the edited-patch editor");
        if (auto* ourEditor = dynamic_cast<YouKnowAudioProcessorEditor*> (editor.get()))
        {
            auto* frequency = findDescendantNamed (*editor, "FREQ");
            ourEditor->refreshContextHelp (frequency, nullptr, true);
            saveSnapshot (renderEditorSnapshot (*editor), "-edited");
        }
    }

    editor.reset();
    processor.releaseResources();
}

void testPlayabilityExtensionsAndChannelPressureInPlugin()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    const auto renderBlocks = [&] (const std::function<void (YouKnowAudioProcessor&)>& configure,
                                   bool sendChannelPressure,
                                   bool sendResetAllControllers,
                                   float velocityNorm)
    {
        YouKnowAudioProcessor processor;
        processor.prepareToPlay (sampleRate, blockSize);
        if (configure)
            configure (processor);
        std::vector<float> left (blockSize * 4, 0.0f);
        std::vector<float> right (blockSize * 4, 0.0f);
        juce::AudioBuffer<float> buffer (2, blockSize);
        for (int b = 0; b < 4; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0)
            {
                if (sendChannelPressure)
                    midi.addEvent (juce::MidiMessage::channelPressureChange (1, 127), 0);
                if (sendResetAllControllers)
                    midi.addEvent (juce::MidiMessage::controllerEvent (1, 121, 0), 4);
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, velocityNorm), 8);
            }
            buffer.clear();
            processor.processBlock (buffer, midi);
            std::copy_n (buffer.getReadPointer (0), blockSize,
                         left.data() + static_cast<std::size_t> (b * blockSize));
            std::copy_n (buffer.getReadPointer (1), blockSize,
                         right.data() + static_cast<std::size_t> (b * blockSize));
        }
        processor.releaseResources();
        return std::pair { left, right };
    };

    const auto maxDiff = [] (const std::vector<float>& a, const std::vector<float>& b)
    {
        double peak = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
            peak = std::max (peak, static_cast<double> (std::abs (a[i] - b[i])));
        return peak;
    };

    // 1. Default 0% / Free / Off remains bit-exact even under MIDI Channel Pressure in both Original and Direct.
    for (const float timing : { 1.0f, 0.0f })
    {
        const auto [plainL, plainR] = renderBlocks (
            [timing] (YouKnowAudioProcessor& p) {
                setParameterValue (p, parameters::originalPerformance, timing);
                p.setCurrentProgram (1);
            }, false, false, 0.7f);
        const auto [pressureL, pressureR] = renderBlocks (
            [timing] (YouKnowAudioProcessor& p) {
                setParameterValue (p, parameters::originalPerformance, timing);
                p.setCurrentProgram (1);
            }, true, false, 0.7f);
        expect (plainL == pressureL && plainR == pressureR,
                "default plugin output changed when Channel Pressure arrived with 0% depths");
    }

    // 2. MIDI Channel Pressure drives Aftertouch VCF, VCA, LFO and is cleared by CC 121.
    for (const char* id : { parameters::aftertouchVcf, parameters::aftertouchVca,
                            parameters::aftertouchLfo })
    {
        const auto setup = [id] (YouKnowAudioProcessor& p)
        {
            setParameterValue (p, parameters::cutoff, 0.30f);
            setParameterValue (p, parameters::lfoRate, 0.80f);
            setParameterValue (p, id, 1.0f);
        };
        const auto [baseL, baseR] = renderBlocks (setup, false, false, 0.8f);
        const auto [atL, atR] = renderBlocks (setup, true, false, 0.8f);
        const auto [resetL, resetR] = renderBlocks (setup, true, true, 0.8f);
        expect (std::max (maxDiff (baseL, atL), maxDiff (baseR, atR)) > 1.0e-3,
                std::string ("MIDI Channel Pressure did not modulate ") + id);
        expect (std::max (maxDiff (baseL, resetL), maxDiff (baseR, resetR)) < 1.0e-3,
                std::string ("CC 121 Reset All Controllers did not clear ") + id);
    }

    // 3. Velocity (VCA/VCF), Velocity VCF/PWM, Unison Spread/Sync, and Chorus Mono reach host audio in BOTH Original (default) and Direct timing.
    for (const float timing : { 1.0f, 0.0f })
    {
        const std::string modeLabel = timing > 0.5f ? "Original" : "Direct";
        const auto [softVelL, softVelR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::cutoff, 1.0f);
            setParameterValue (p, parameters::vcfEnv, 0.0f);
            setParameterValue (p, parameters::velocity, 1.0f);
        }, false, false, 0.15f);
        const auto [hardVelL, hardVelR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::cutoff, 1.0f);
            setParameterValue (p, parameters::vcfEnv, 0.0f);
            setParameterValue (p, parameters::velocity, 1.0f);
        }, false, false, 1.0f);
        expect (std::max (maxDiff (softVelL, hardVelL), maxDiff (softVelR, hardVelR)) > 1.0e-2,
                "Velocity (velocityDepth) did not reach plugin output in " + modeLabel);

        const auto [softVcfL, softVcfR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::cutoff, 0.25f);
            setParameterValue (p, parameters::velocityVcf, 1.0f);
        }, false, false, 0.15f);
        const auto [hardVcfL, hardVcfR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::cutoff, 0.25f);
            setParameterValue (p, parameters::velocityVcf, 1.0f);
        }, false, false, 1.0f);
        expect (std::max (maxDiff (softVcfL, hardVcfL), maxDiff (softVcfR, hardVcfR)) > 1.0e-3,
                "Velocity VCF did not reach plugin output in " + modeLabel);

        const auto [softPwmL, softPwmR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::saw, 0.0f);
            setParameterValue (p, parameters::pulse, 1.0f);
            setParameterValue (p, parameters::velocityPwm, 1.0f);
        }, false, false, 0.15f);
        const auto [hardPwmL, hardPwmR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::saw, 0.0f);
            setParameterValue (p, parameters::pulse, 1.0f);
            setParameterValue (p, parameters::velocityPwm, 1.0f);
        }, false, false, 1.0f);
        expect (std::max (maxDiff (softPwmL, hardPwmL), maxDiff (softPwmR, hardPwmR)) > 1.0e-3,
                "Velocity PWM did not reach plugin output in " + modeLabel);

        // Unison Sync after releasing polyphonic note 60 + 55.
        const auto renderSync = [&] (float syncVal) {
            YouKnowAudioProcessor processor;
            processor.prepareToPlay (sampleRate, blockSize);
            setParameterValue (processor, parameters::originalPerformance, timing);
            setParameterValue (processor, parameters::calibration, 0.0f);
            setParameterValue (processor, parameters::sub, 0.5f);
            processor.setKeyModeFromUi (KeyMode::Poly1);
            juce::AudioBuffer<float> buf (2, blockSize);
            for (int b = 0; b < 3; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0) { midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0); midi.addEvent (juce::MidiMessage::noteOn (1, 55, 0.8f), 8); }
                buf.clear(); processor.processBlock (buf, midi);
            }
            for (int b = 0; b < 3; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0) { midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0); midi.addEvent (juce::MidiMessage::noteOff (1, 55), 8); }
                buf.clear(); processor.processBlock (buf, midi);
            }
            processor.setKeyModeFromUi (KeyMode::Unison);
            setParameterValue (processor, parameters::unisonSync, syncVal);
            for (int b = 0; b < 2; ++b)
            {
                juce::MidiBuffer empty;
                buf.clear();
                processor.processBlock (buf, empty);
            }
            std::vector<float> outL (blockSize * 4), outR (blockSize * 4);
            for (int b = 0; b < 4; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
                buf.clear(); processor.processBlock (buf, midi);
                std::copy_n (buf.getReadPointer (0), blockSize, outL.data() + static_cast<std::size_t> (b * blockSize));
                std::copy_n (buf.getReadPointer (1), blockSize, outR.data() + static_cast<std::size_t> (b * blockSize));
            }
            processor.releaseResources();
            return std::pair { outL, outR };
        };
        const auto [freeSyncL, freeSyncR] = renderSync (0.0f);
        const auto [onSyncL, onSyncR] = renderSync (1.0f);
        expect (std::max (maxDiff (freeSyncL, onSyncL), maxDiff (freeSyncR, onSyncR)) > 1.0e-3,
                "Unison Phase Sync did not alter unison attack in " + modeLabel);

        const auto [spreadL, spreadR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::calibration, 0.0f);
            p.setKeyModeFromUi (KeyMode::Unison);
            setParameterValue (p, parameters::unisonSpread, 1.0f);
        }, false, false, 0.8f);
        expect (maxDiff (spreadL, spreadR) > 1.0e-3,
                "Unison Spread did not produce stereo width in " + modeLabel);

        const auto [chorusMonoL, chorusMonoR] = renderBlocks ([timing] (YouKnowAudioProcessor& p) {
            setParameterValue (p, parameters::originalPerformance, timing);
            setParameterValue (p, parameters::calibration, 0.0f);
            p.setChorusModeFromUi (ChorusMode::One);
            setParameterValue (p, parameters::chorusMono, 1.0f);
        }, false, false, 0.8f);
        expect (maxDiff (chorusMonoL, chorusMonoR) < 1.0e-4,
                "Chorus Mono did not fold chorus wet return to mono in " + modeLabel);
    }
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    if (std::getenv ("YOUKNOW_MIDI_TEST_ONLY") != nullptr)
    {
        testVariableHostBlockSizesPreserveTheTimeline();
        testAdjacentMidiNotesAreIndependentOfSameSampleInsertionOrder();
        testMidiNoteOrderingPreservesOverlapsAndZeroLengthNotes();
        testNonNoteMidiEventsAreBarriersToNoteReordering();
        testZeroFrameMidiNoteOrderingKeepsOriginalTimestamps();
        testShortNoteInsideOneBlockIsHeard();
        testUiKeyboardPressAndReleaseIsHeard();
        testUiKeyboardDuplicatePressesBalanceTheirRelease();
        testUiKeyboardChannelsKeepIndependentSamePitchOwners();
        testMidiGlobalReleaseRetiresUiOwnership();
        testDroppedUiPressCannotReleaseAnExternalMidiNote();
        testDeferredKeyboardResetBalancesANewerUiPress();
        testUiKeyboardUsesNativeContactsAndRetainsExtendedKeys();
        testTimingModeSwitchRetiresOldUiKeyOwnership();
        testMalformedChannelMessagesAreIgnored();
        testAllNotesOffReleasesAndAllSoundOffCuts();
        testHoldLatchesOnAnyNonZeroValue();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_PRESET_TEST_ONLY") != nullptr)
    {
        testFactoryProgramsLoad();
        testOriginalProductProgramsPreserveFactorySlotsAndState();
        testProductBassVoiceCountsInBothPlaybackModes();
        testOutputTrimRecallsAndPreservesSavedLevels();
        testEveryProductProgramRestoresEveryParameter();
        testEditedFlagFollowsTheCompleteProgram();
        testSelectedProgramSurvivesAStateRoundTrip();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_OUTPUT_TRIM_TEST_ONLY") != nullptr)
    {
        testPublicParameterOrderMatchesTheSharedList();
        testParameterContract();
        testDisplayedParameterTextIsStableWhenReentered();
        testProductBassVoiceCountsInBothPlaybackModes();
        testOutputTrimRecallsAndPreservesSavedLevels();
        testOutputTrimReachesHostAudio();
        testEveryProductProgramRestoresEveryParameter();
        testEditedFlagFollowsTheCompleteProgram();
        testEveryStoredPatchFieldRecallsWithoutMovingPerformanceControls();
        testEveryInteractiveEditorControlExplainsItself();
        testHelpStripPrintsEveryExplanationInFull();
        testEditorBuildsAndRenders();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    // The render tier (YouKnow.EditorRender): the README screenshot and its
    // minimum, maximum and edited-patch siblings, checked for size and detail.
    if (std::getenv ("YOUKNOW_EDITOR_RENDER_TEST_ONLY") != nullptr)
    {
        expect (std::getenv ("YOUKNOW_EDITOR_SNAPSHOT") != nullptr,
                "the render tier needs YOUKNOW_EDITOR_SNAPSHOT");
        testEditorBuildsAndRenders();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_PRODUCT_FIDELITY_TEST_ONLY") != nullptr)
    {
        testProductFidelitySurvivesHostLifecycle();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_OUTPUT_CONNECTION_TEST_ONLY") != nullptr)
    {
        testPublicParameterOrderMatchesTheSharedList();
        testParameterContract();
        testOutputConnectionsSurviveStateAndToneChanges();
        testOutputConnectionsReachMonoAndStereoAudio();
        testEveryProductProgramRestoresEveryParameter();
        testEditedFlagFollowsTheCompleteProgram();
        testPersistentContextHelpAndValueBubbles();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_HOST_RECALL_TEST_ONLY") != nullptr)
    {
        testMalformedStateCannotReplaceAWorkingPreset();
        testStateSaveIncludesUnreflectedMidiTone();
        testSysExExportUsesCoherentCurrentTone();
        testStateSavePreservesEditsAfterMidiReflection();
        testPatchFileImportAppliesFirstPatchAndCountsTheRest();
        testPatchFileImportSeparatesRealTimeBytesFromToneFrames();
        testLaterRecallSupersedesPendingMidi();
        testOrderedSysExAffectsAudioWithoutTheMessageThread();
        testReflectionAckCannotRetireShadowAgainstAStaleSnapshot();
        testOverflowedMidiReflectionCoalescesWithoutDroppingAudioEvents();
        testSingleParameterOverflowResyncPreservesLaterUnrelatedEdit();
        testReentrantStateSaveReturnsThePreRecallSnapshot();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_EDITOR_FILES_TEST_ONLY") != nullptr)
    {
        testPatchExportProtectsTheResolvedFilename();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (std::getenv ("YOUKNOW_PARAMETER_TEXT_TEST_ONLY") != nullptr)
    {
        testDisplayedParameterTextIsStableWhenReentered();
        return failureCount == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    testPublicParameterOrderMatchesTheSharedList();
    testParameterContract();
    testParameterTextRoundTrips();
    testDisplayedParameterTextIsStableWhenReentered();
    testProcessingProducesSound();
    testProductFidelitySurvivesHostLifecycle();
    testOutputConnectionsSurviveStateAndToneChanges();
    testOutputConnectionsReachMonoAndStereoAudio();
    testVariableHostBlockSizesPreserveTheTimeline();
    testAdjacentMidiNotesAreIndependentOfSameSampleInsertionOrder();
    testMidiNoteOrderingPreservesOverlapsAndZeroLengthNotes();
    testNonNoteMidiEventsAreBarriersToNoteReordering();
    testZeroFrameMidiNoteOrderingKeepsOriginalTimestamps();
    testOscilloscopeCanBeReadWhileAudioWrites();
    testOscilloscopeRetainsTheNewestSamplesFromLargeBlocks();
    testInitProgramHasHeadroomUnderASixKeyChord();
    testReportedDspLatencyIsForwardedForEveryNumericalPath();
    testShortNoteInsideOneBlockIsHeard();
    testUiKeyboardPressAndReleaseIsHeard();
    testUiKeyboardDuplicatePressesBalanceTheirRelease();
    testUiKeyboardChannelsKeepIndependentSamePitchOwners();
    testMidiGlobalReleaseRetiresUiOwnership();
    testDroppedUiPressCannotReleaseAnExternalMidiNote();
    testDeferredKeyboardResetBalancesANewerUiPress();
    testUiKeyboardUsesNativeContactsAndRetainsExtendedKeys();
    testTimingModeSwitchRetiresOldUiKeyOwnership();
    testMalformedChannelMessagesAreIgnored();
    testDeferredQualitySwitchIsNotAutomatable();
    testVcfTanhSelectorDrivesTheEngine();
    testVcfFastEarlySelectorDrivesTheEngine();
    testVcfSolverSelectorDrivesTheEngine();
    testAllNotesOffReleasesAndAllSoundOffCuts();
    testChannelModeMessagesReleaseLikeAllNotesOff();
    testHoldLatchesOnAnyNonZeroValue();
    testTransportOfControllers();
    testResetAllControllersLiftsHoldAndCentresTheWheels();
    testUiPerformanceLeverMatchesMidiAndCoalesces();
    testPerformanceAutomationPersistsOnlyInSessionState();
    testPerformanceLeverSpringsAndEditorCloseNeutralisesIt();
    testPerformanceLeverAutomationGesturesAndHostFeedback();
    testPanicSilencesEverything();
    testStateRoundTripAndMigration();
    testMalformedStateCannotReplaceAWorkingPreset();
    testLegacySplitModeMigration();
    testEveryStoredPatchFieldRecallsWithoutMovingPerformanceControls();
    testPwmSliderStopsWhereTheLoadedPotStops();
    testRandomizerPreservesQualityAndLevel();
    testBusLayoutsAndTail();
    testMonoBusCarriesTheLMonoJackFold();
    testBypassSilencesOutputAndKeepsMidiStateMoving();
    testHostResetClearsRuntimeStateWithoutUnpreparing();
    testHostResetKeepsTheModelledChassisWarm();
    testBypassedTelemetryShowsTheSilenceTheHostReceives();
    testReleaseResourcesRetiresThePanelReadouts();
    testHostResetDoesNotWaitForTheUiKeyboard();
    testProgramChangeRecallsEveryHardwareSlot();
    testProgramChangeAffectsFollowingNoteWithoutTheMessageThread();
    testZeroSampleBlockStillHandlesProgramAndSysEx();
    testSysExPatchRoundTripsThroughTheParameters();
    testHardwarePatchFramingReachesLiveAndFilePaths();
    testPatchFileImportAppliesFirstPatchAndCountsTheRest();
    testPatchFileImportSeparatesRealTimeBytesFromToneFrames();
    testLaterRecallSupersedesPendingMidi();
    testOrderedSysExAffectsAudioWithoutTheMessageThread();
    testReflectionAckCannotRetireShadowAgainstAStaleSnapshot();
    testSingleParameterSysExDoesNotDisturbAnythingElse();
    testAWholeBankTransferIsNotDropped();
    testOverflowedMidiReflectionCoalescesWithoutDroppingAudioEvents();
    testSingleParameterOverflowResyncPreservesLaterUnrelatedEdit();
    testSelectedProgramSurvivesAStateRoundTrip();
    testConcurrentProgramRecallSavesACoherentState();
    testStateSaveIncludesUnreflectedMidiTone();
    testSysExExportUsesCoherentCurrentTone();
    testStateSavePreservesEditsAfterMidiReflection();
    testReentrantStateSaveReturnsThePreRecallSnapshot();
    testForeignSysExLeavesThePatchAlone();
    testLegacyAutomationIdsStillReachTheSwitches();
    testLaterEditorPairEditSupersedesPendingLegacyAutomation();
    testRepeatedPolyPressSupersedesPendingLegacyAutomation();
    testLegacyAutomationIsHeardWithoutTheMessageThread();
    testForwardedLegacyChorusDoesNotOverrideALaterPresetRecall();
    testPendingLegacyChorusDoesNotOverrideALaterPresetRecall();
    testLegacyForwarderCanonicalisesBothPolyLampsOff();
    testRestoringASessionDoesNotOverwriteItsOwnModeSwitches();
    testPendingLegacyModesDoNotOverrideALaterStateRestore();
    testLegacyAutomationBetweenRestoreAndFirstBlockIsHonoured();
    testEditedFlagFollowsTheCompleteProgram();
    testColdStartProgramAndEditorAreInSync();
    testFactoryProgramsLoad();
    testOriginalProductProgramsPreserveFactorySlotsAndState();
    testProductBassVoiceCountsInBothPlaybackModes();
    testOutputTrimRecallsAndPreservesSavedLevels();
    testOutputTrimReachesHostAudio();
    testHardwareProgrammerAddressesCompleteFactoryBank();
    testDerivedOriginalPanelSwitchesDriveTheirExistingParameters();
    testEveryProductProgramRestoresEveryParameter();
    testEveryPanelLegendFitsInTheRealFont();
    testQualitySelectorDrivesTheEngine();
    testEveryInteractiveEditorControlExplainsItself();
    testPersistentContextHelpAndValueBubbles();
    testHelpStripPrintsEveryExplanationInFull();
    testEditorContrastAndFocusContract();
    testKeyboardFocusAndHoverShareContextHelp();
    testEditorReloadButtonDiscardsPatchEdits();
    testEditorRandomizeStrengthsAndReset();
    testClickingTheSelectedRadioKeepsItsLampLit();
    testChorusSelectionOnlyRunsForARealPress();
    testChorusButtonTransitionsAreAtomicForReentrantStateSaves();
    testPolyButtonTransitionsAreAtomicForReentrantStateSaves();
    testProgrammerRowKeysShareOneKeyFace();
    testPerformanceLeverKeepsTheAxisStillHeld();
    testPolyButtonsKeepAValidFirmwareLatch();
    testPatchExportProtectsTheResolvedFilename();
    testPlayabilityExtensionsAndChannelPressureInPlugin();
    testEditorBuildsAndRenders();

    if (failureCount != 0)
    {
        std::cerr << failureCount << " YouKnow plug-in check(s) failed.\n";
        return EXIT_FAILURE;
    }
    std::cout << "All YouKnow plug-in checks passed.\n";
    return EXIT_SUCCESS;
}
