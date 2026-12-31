#ifndef __AnkiAudio_SoundBank_H__
#define __AnkiAudio_SoundBank_H__

#include "json/json.h"
#include "util/helpers/noncopyable.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Anki {
namespace AudioEngine {

static constexpr uint32_t kSoundSampleRate = 32000;
static constexpr int kNone = -1;

uint32_t SoundId( const std::string& name );
float DecibelsToGain( float decibels );

enum class CurveShape : uint8_t {
  Log3,
  Sine,
  Log1,
  InverseSCurve,
  Linear,
  SCurve,
  Exp1,
  SineReciprocal,
  Exp3,
  Constant
};

float ApplyShape( CurveShape shape, float t );

struct Curve {
  enum class Property : uint8_t { Level, Pitch, Lowpass, Highpass };
  struct Point {
    float x;
    float y;
    CurveShape shape;
  };

  uint32_t parameter = 0;
  Property property = Property::Level;
  std::vector<Point> points;

  float Evaluate( float x ) const;
};

struct StateVolumes {
  int stateGroup = kNone;
  std::unordered_map<uint32_t, float> volumes;
};

struct FilterConfig {
  std::string type;
  Json::Value settings;
};

struct SoundData {
  enum class Codec : uint32_t { Pcm = 0, Adpcm = 1 };
  static constexpr uint32_t kBlockBytes = 36;
  static constexpr uint32_t kBlockSamples = 64;

  Codec codec = Codec::Pcm;
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint32_t sampleCount = 0;
  uint32_t loopStart = 0;
  uint32_t loopEnd = 0;

  void DecodeBlock( uint32_t block, float* out ) const;
};

struct SoundNode {
  enum class Type : uint8_t { Sound, Group, Random, Sequence, Switch };
  enum class Transition : uint8_t { None, Crossfade, CrossfadePower, Delay, TriggerRate };

  Type type = Type::Sound;
  int parent = kNone;
  int bus = kNone;
  float volume = 0.f;
  float pitch = 0.f;
  float lowpass = 0.f;
  float highpass = 0.f;
  std::pair<float, float> volumeRandom{ 0.f, 0.f };
  std::pair<float, float> pitchRandom{ 0.f, 0.f };
  uint32_t delay = 0;
  float priority = 50.f;
  bool hasPriority = false;

  uint32_t limit = 0;
  bool limitKeepsOldest = false;
  bool limitIsShared = false;
  bool ignoresParentLimit = false;

  std::vector<std::pair<int, float>> sends;
  std::vector<Curve> curves;
  std::vector<StateVolumes> states;
  std::vector<const FilterConfig*> filters;

  const SoundData* sound = nullptr;
  uint32_t silence = 0;
  int stream = kNone;
  uint32_t loops = 1;

  std::vector<int> items;
  std::vector<float> weights;
  bool shuffle = false;
  uint32_t avoidRepeats = 0;
  bool continuous = false;
  Transition transition = Transition::None;
  uint32_t transitionLength = 0;

  uint32_t switchGroup = 0;
  bool isState = false;
  uint32_t defaultCase = 0;
  std::unordered_map<uint32_t, std::vector<int>> cases;
  bool live = false;
  uint32_t fadeOut = 0;
  uint32_t fadeIn = 0;
};

struct SoundBus {
  struct Duck {
    int bus;
    float volume;
    uint32_t fadeOut;
    uint32_t fadeIn;
    uint32_t hold;
    CurveShape shape;
  };

  int parent = kNone;
  float volume = 0.f;
  std::vector<Curve> curves;
  std::vector<StateVolumes> states;
  std::vector<Duck> ducks;
  std::vector<const FilterConfig*> filters;
};

struct SoundAction {
  enum class Type : uint8_t {
    Play,
    Stop,
    StopAll,
    Pause,
    Resume,
    Pitch,
    ResetPlaylist,
    State,
    Switch,
    Parameter,
    ResetParameter
  };

  Type type = Type::Play;
  int node = kNone;
  bool everywhere = false;
  std::vector<int> except;
  uint32_t group = 0;
  uint32_t value = 0;
  float amount = 0.f;
  uint32_t fade = 0;
  CurveShape shape = CurveShape::Linear;
  uint32_t delay = 0;
  float probability = 100.f;
};

struct SoundParameter {
  enum class Smoothing : uint8_t { None, Slew, Filter };

  float defaultValue = 0.f;
  Smoothing smoothing = Smoothing::None;
  float up = 0.f;
  float down = 0.f;
};

struct ParameterSwitch {
  uint32_t parameter = 0;
  std::vector<std::pair<float, uint32_t>> points;
};

struct StateGroup {
  uint32_t id = 0;
  uint32_t fade = 0;
};

class SoundBank : private Util::noncopyable {
public:
  ~SoundBank();

  bool Load( const std::string& folder );

  const std::vector<SoundAction>* FindEvent( uint32_t eventId ) const;

  std::vector<SoundNode> nodes;
  std::vector<SoundBus> buses;
  std::vector<StateGroup> stateGroups;
  std::unordered_map<uint32_t, SoundParameter> parameters;
  std::unordered_map<uint32_t, ParameterSwitch> switches;
  std::unordered_map<uint32_t, std::vector<SoundAction>> events;

private:
  using NameMap = std::unordered_map<std::string, int>;

  bool LoadSounds( const std::string& path );
  void LoadNode( const Json::Value& json, SoundNode& node ) const;
  void LoadBus( const Json::Value& json, SoundBus& bus ) const;
  SoundAction LoadAction( const Json::Value& json ) const;
  std::vector<Curve> LoadCurves( const Json::Value& json ) const;
  std::vector<StateVolumes> LoadStates( const Json::Value& json ) const;
  std::vector<const FilterConfig*> LoadFilters( const Json::Value& json ) const;

  std::unordered_map<uint32_t, SoundData> _sounds;
  std::unordered_map<std::string, FilterConfig> _filters;
  NameMap _nodeNames;
  NameMap _busNames;
  NameMap _stateNames;
  void* _file = nullptr;
  size_t _fileSize = 0;
};

} // AudioEngine
} // Anki

#endif // __AnkiAudio_SoundBank_H__
