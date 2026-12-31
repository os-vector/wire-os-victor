#include "engine/sound/soundBank.h"
#include "util/logging/logging.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_CHANNEL "Audio"

namespace Anki {
namespace AudioEngine {

constexpr uint32_t SoundData::kBlockBytes;
constexpr uint32_t SoundData::kBlockSamples;

namespace {

constexpr char kPackMagic[] = "VSND";
constexpr uint32_t kPackVersion = 1;

struct PackHeader {
  char magic[4];
  uint32_t version;
  uint32_t count;
};

struct PackEntry {
  uint32_t id;
  uint32_t codec;
  uint32_t offset;
  uint32_t sampleCount;
  uint32_t loopStart;
  uint32_t loopEnd;
};

constexpr int kStepCount = 89;
constexpr int kSteps[kStepCount] = {
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
  130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
  1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
  7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
constexpr int kIndexChanges[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
constexpr float kSampleScale = 1.f / 32768.f;

uint32_t MillisecondsToSamples( const Json::Value& ms )
{
  return static_cast<uint32_t>( ms.asDouble() * kSoundSampleRate / 1000.0 );
}

CurveShape ShapeFromName( const std::string& name )
{
  static const std::unordered_map<std::string, CurveShape> kShapes = {
    { "log3", CurveShape::Log3 },
    { "sine", CurveShape::Sine },
    { "log1", CurveShape::Log1 },
    { "inv_scurve", CurveShape::InverseSCurve },
    { "linear", CurveShape::Linear },
    { "scurve", CurveShape::SCurve },
    { "exp1", CurveShape::Exp1 },
    { "sine_recip", CurveShape::SineReciprocal },
    { "exp3", CurveShape::Exp3 },
    { "constant", CurveShape::Constant },
  };
  const auto it = kShapes.find( name );
  return ( it != kShapes.end() ) ? it->second : CurveShape::Linear;
}

int FindName( const std::unordered_map<std::string, int>& names, const std::string& name )
{
  const auto it = names.find( name );
  if ( it == names.end() ) {
    LOG_ERROR( "SoundBank.FindName", "'%s' is not in the bank", name.c_str() );
    return kNone;
  }
  return it->second;
}

std::pair<float, float> LoadRange( const Json::Value& json )
{
  if ( json.isNull() ) {
    return { 0.f, 0.f };
  }
  return { json[0].asFloat(), json[1].asFloat() };
}

} // namespace

uint32_t SoundId( const std::string& name )
{
  if ( !name.empty() && name[0] == '#' ) {
    return static_cast<uint32_t>( strtoul( name.c_str() + 1, nullptr, 10 ) );
  }
  if ( name == "None" ) {
    return 0;
  }
  uint32_t hash = 2166136261u;
  for ( const char c : name ) {
    hash = ( hash * 16777619u ) ^ static_cast<uint8_t>( std::tolower( static_cast<unsigned char>( c ) ) );
  }
  return hash;
}

float DecibelsToGain( float decibels )
{
  return std::pow( 10.f, decibels * 0.05f );
}

float ApplyShape( CurveShape shape, float t )
{
  constexpr float kHalfPi = 1.57079633f;
  switch ( shape ) {
    case CurveShape::Log3:
      return 1.f - ( 1.f - t ) * ( 1.f - t ) * ( 1.f - t );
    case CurveShape::Sine:
      return std::sin( t * kHalfPi );
    case CurveShape::Log1:
      return t * ( 3.f - t ) * 0.5f;
    case CurveShape::InverseSCurve:
      return ( t <= 0.5f ) ? 2.f * t * ( 1.f - t ) : 1.f - 2.f * t * ( 1.f - t );
    case CurveShape::Linear:
      return t;
    case CurveShape::SCurve:
      return t * t * ( 3.f - 2.f * t );
    case CurveShape::Exp1:
      return t * ( t + 1.f ) * 0.5f;
    case CurveShape::SineReciprocal:
      return 1.f - std::cos( t * kHalfPi );
    case CurveShape::Exp3:
      return t * t * t;
    case CurveShape::Constant:
      return 0.f;
  }
  return t;
}

float Curve::Evaluate( float x ) const
{
  if ( x <= points.front().x ) {
    return points.front().y;
  }
  for ( size_t i = 1; i < points.size(); ++i ) {
    const Point& to = points[i];
    if ( x < to.x ) {
      const Point& from = points[i - 1];
      return from.y + ( to.y - from.y ) * ApplyShape( from.shape, ( x - from.x ) / ( to.x - from.x ) );
    }
  }
  return points.back().y;
}

void SoundData::DecodeBlock( uint32_t block, float* out ) const
{
  if ( codec == Codec::Pcm ) {
    const int16_t* samples = reinterpret_cast<const int16_t*>( data ) + block * kBlockSamples;
    const uint32_t count = std::min( kBlockSamples, sampleCount - block * kBlockSamples );
    for ( uint32_t i = 0; i < count; ++i ) {
      out[i] = samples[i] * kSampleScale;
    }
    std::fill( out + count, out + kBlockSamples, 0.f );
    return;
  }

  const uint8_t* in = data + block * kBlockBytes;
  int predicted = static_cast<int16_t>( in[0] | ( in[1] << 8 ) );
  int index = std::min<int>( in[2], kStepCount - 1 );
  out[0] = predicted * kSampleScale;
  for ( uint32_t i = 1; i < kBlockSamples; ++i ) {
    const uint8_t pair = in[4 + ( i - 1 ) / 2];
    const int nibble = ( i & 1 ) ? ( pair & 0xF ) : ( pair >> 4 );
    const int delta = ( ( ( nibble & 7 ) * 2 + 1 ) * kSteps[index] ) >> 3;
    predicted += ( nibble & 8 ) ? -delta : delta;
    predicted = std::max( -32768, std::min( 32767, predicted ) );
    index = std::max( 0, std::min( kStepCount - 1, index + kIndexChanges[nibble & 7] ) );
    out[i] = predicted * kSampleScale;
  }
}

SoundBank::~SoundBank()
{
  if ( _file != nullptr ) {
    munmap( _file, _fileSize );
  }
}

const std::vector<SoundAction>* SoundBank::FindEvent( uint32_t eventId ) const
{
  const auto it = events.find( eventId );
  return ( it != events.end() ) ? &it->second : nullptr;
}

bool SoundBank::LoadSounds( const std::string& path )
{
  const int fd = open( path.c_str(), O_RDONLY | O_CLOEXEC );
  if ( fd < 0 ) {
    LOG_ERROR( "SoundBank.LoadSounds", "Can't open %s: %s", path.c_str(), strerror( errno ) );
    return false;
  }
  struct stat info;
  fstat( fd, &info );
  _fileSize = info.st_size;
  void* file = mmap( nullptr, _fileSize, PROT_READ, MAP_PRIVATE, fd, 0 );
  close( fd );
  if ( file == MAP_FAILED ) {
    LOG_ERROR( "SoundBank.LoadSounds", "Can't map %s: %s", path.c_str(), strerror( errno ) );
    return false;
  }
  _file = file;

  const uint8_t* bytes = static_cast<const uint8_t*>( _file );
  const PackHeader* header = reinterpret_cast<const PackHeader*>( bytes );
  if ( _fileSize < sizeof( PackHeader ) || memcmp( header->magic, kPackMagic, 4 ) != 0 ||
       header->version != kPackVersion || _fileSize < sizeof( PackHeader ) + header->count * sizeof( PackEntry ) ) {
    LOG_ERROR( "SoundBank.LoadSounds", "%s is not a sound pack this engine can read", path.c_str() );
    return false;
  }

  const PackEntry* entries = reinterpret_cast<const PackEntry*>( bytes + sizeof( PackHeader ) );
  for ( uint32_t i = 0; i < header->count; ++i ) {
    const PackEntry& entry = entries[i];
    SoundData sound;
    sound.codec = static_cast<SoundData::Codec>( entry.codec );
    sound.data = bytes + entry.offset;
    sound.sampleCount = entry.sampleCount;
    if ( sound.codec == SoundData::Codec::Adpcm ) {
      const uint32_t blocks = ( entry.sampleCount + SoundData::kBlockSamples - 1 ) / SoundData::kBlockSamples;
      sound.size = blocks * SoundData::kBlockBytes;
    } else {
      sound.size = entry.sampleCount * sizeof( int16_t );
    }
    const bool hasLoop = ( entry.loopEnd > entry.loopStart ) && ( entry.loopEnd < entry.sampleCount );
    sound.loopStart = hasLoop ? entry.loopStart : 0;
    sound.loopEnd = hasLoop ? entry.loopEnd + 1 : entry.sampleCount;
    if ( entry.offset + sound.size > _fileSize ) {
      LOG_ERROR( "SoundBank.LoadSounds", "%s is cut short", path.c_str() );
      return false;
    }
    _sounds.emplace( entry.id, sound );
  }
  return true;
}

std::vector<Curve> SoundBank::LoadCurves( const Json::Value& json ) const
{
  static const std::unordered_map<std::string, Curve::Property> kProperties = {
    { "level", Curve::Property::Level },
    { "pitch", Curve::Property::Pitch },
    { "lowpass", Curve::Property::Lowpass },
    { "highpass", Curve::Property::Highpass },
  };
  std::vector<Curve> curves;
  for ( const Json::Value& entry : json ) {
    Curve curve;
    curve.parameter = SoundId( entry["parameter"].asString() );
    curve.property = kProperties.at( entry["property"].asString() );
    for ( const Json::Value& point : entry["points"] ) {
      curve.points.push_back( { point[0].asFloat(), point[1].asFloat(), ShapeFromName( point[2].asString() ) } );
    }
    curves.push_back( std::move( curve ) );
  }
  return curves;
}

std::vector<StateVolumes> SoundBank::LoadStates( const Json::Value& json ) const
{
  std::vector<StateVolumes> states;
  for ( const std::string& group : json.getMemberNames() ) {
    StateVolumes volumes;
    volumes.stateGroup = FindName( _stateNames, group );
    for ( const std::string& state : json[group].getMemberNames() ) {
      volumes.volumes.emplace( SoundId( state ), json[group][state].asFloat() );
    }
    states.push_back( std::move( volumes ) );
  }
  return states;
}

std::vector<const FilterConfig*> SoundBank::LoadFilters( const Json::Value& json ) const
{
  std::vector<const FilterConfig*> filters;
  for ( const Json::Value& name : json ) {
    const auto it = _filters.find( name.asString() );
    if ( it != _filters.end() ) {
      filters.push_back( &it->second );
    } else {
      LOG_ERROR( "SoundBank.LoadFilters", "'%s' is not in the bank", name.asString().c_str() );
    }
  }
  return filters;
}

void SoundBank::LoadBus( const Json::Value& json, SoundBus& bus ) const
{
  if ( json.isMember( "parent" ) ) {
    bus.parent = FindName( _busNames, json["parent"].asString() );
  }
  bus.volume = json.get( "volume", 0.f ).asFloat();
  bus.curves = LoadCurves( json["curves"] );
  bus.states = LoadStates( json["states"] );
  bus.filters = LoadFilters( json["filters"] );
  const Json::Value& ducks = json["ducks"];
  for ( const std::string& target : ducks.getMemberNames() ) {
    const Json::Value& duck = ducks[target];
    bus.ducks.push_back( { FindName( _busNames, target ),
                           duck["volume"].asFloat(),
                           MillisecondsToSamples( duck["fade_out_ms"] ),
                           MillisecondsToSamples( duck["fade_in_ms"] ),
                           MillisecondsToSamples( duck["hold_ms"] ),
                           ShapeFromName( duck["curve"].asString() ) } );
  }
}

void SoundBank::LoadNode( const Json::Value& json, SoundNode& node ) const
{
  if ( json.isMember( "parent" ) ) {
    node.parent = FindName( _nodeNames, json["parent"].asString() );
  }
  if ( json.isMember( "bus" ) ) {
    node.bus = FindName( _busNames, json["bus"].asString() );
  }
  node.volume = json.get( "volume", 0.f ).asFloat();
  node.pitch = json.get( "pitch", 0.f ).asFloat();
  node.lowpass = json.get( "lowpass", 0.f ).asFloat();
  node.highpass = json.get( "highpass", 0.f ).asFloat();
  node.volumeRandom = LoadRange( json["volume_random"] );
  node.pitchRandom = LoadRange( json["pitch_random"] );
  node.delay = MillisecondsToSamples( json["delay_ms"] );
  node.hasPriority = json.isMember( "priority" );
  node.priority = json.get( "priority", 50.f ).asFloat();
  if ( json.isMember( "limit" ) ) {
    const Json::Value& limit = json["limit"];
    node.limit = limit["count"].asUInt();
    node.limitKeepsOldest = ( limit["keep"].asString() == "oldest" );
    node.limitIsShared = limit["shared"].asBool();
  }
  node.ignoresParentLimit = json["ignore_parent_limit"].asBool();
  for ( const std::string& bus : json["sends"].getMemberNames() ) {
    node.sends.emplace_back( FindName( _busNames, bus ), DecibelsToGain( json["sends"][bus].asFloat() ) );
  }
  node.curves = LoadCurves( json["curves"] );
  node.states = LoadStates( json["states"] );
  node.filters = LoadFilters( json["filters"] );

  const std::string type = json["type"].asString();
  if ( type == "sound" ) {
    node.type = SoundNode::Type::Sound;
    node.loops = json.get( "loops", 1 ).asUInt();
    node.silence = MillisecondsToSamples( json["silence_ms"] );
    node.stream = json.get( "stream", kNone ).asInt();
    if ( json.isMember( "file" ) ) {
      const auto it = _sounds.find( SoundId( json["file"].asString() ) );
      if ( it != _sounds.end() ) {
        node.sound = &it->second;
      } else {
        LOG_ERROR( "SoundBank.LoadNode", "'%s' is not in the sound pack", json["file"].asString().c_str() );
      }
    }
    return;
  }

  for ( const Json::Value& item : json["items"] ) {
    const bool hasWeight = item.isArray();
    node.items.push_back( FindName( _nodeNames, hasWeight ? item[0].asString() : item.asString() ) );
    node.weights.push_back( hasWeight ? item[1].asFloat() : 1.f );
  }
  if ( type == "group" ) {
    node.type = SoundNode::Type::Group;
  } else if ( type == "switch" ) {
    node.type = SoundNode::Type::Switch;
    node.isState = json.isMember( "state" );
    node.switchGroup = SoundId( json[node.isState ? "state" : "switch"].asString() );
    node.defaultCase = SoundId( json["default"].asString() );
    for ( const std::string& name : json["cases"].getMemberNames() ) {
      std::vector<int>& items = node.cases[SoundId( name )];
      for ( const Json::Value& item : json["cases"][name] ) {
        items.push_back( FindName( _nodeNames, item.asString() ) );
      }
    }
    node.live = json["live"].asBool();
    node.fadeOut = MillisecondsToSamples( json["fade_out_ms"] );
    node.fadeIn = MillisecondsToSamples( json["fade_in_ms"] );
  } else {
    static const std::unordered_map<std::string, SoundNode::Transition> kTransitions = {
      { "", SoundNode::Transition::None },
      { "crossfade", SoundNode::Transition::Crossfade },
      { "crossfade_power", SoundNode::Transition::CrossfadePower },
      { "delay", SoundNode::Transition::Delay },
      { "trigger_rate", SoundNode::Transition::TriggerRate },
    };
    node.type = ( type == "sequence" ) ? SoundNode::Type::Sequence : SoundNode::Type::Random;
    node.shuffle = json["shuffle"].asBool();
    node.avoidRepeats = json["avoid_repeats"].asUInt();
    node.continuous = json["continuous"].asBool();
    node.loops = json.get( "loops", 1 ).asUInt();
    node.transition = kTransitions.at( json["transition"].asString() );
    node.transitionLength = MillisecondsToSamples( json["transition_ms"] );
  }
}

SoundAction SoundBank::LoadAction( const Json::Value& json ) const
{
  static const std::unordered_map<std::string, SoundAction::Type> kTypes = {
    { "play", SoundAction::Type::Play },
    { "stop", SoundAction::Type::Stop },
    { "stop_all", SoundAction::Type::StopAll },
    { "pause", SoundAction::Type::Pause },
    { "resume", SoundAction::Type::Resume },
    { "pitch", SoundAction::Type::Pitch },
    { "reset_playlist", SoundAction::Type::ResetPlaylist },
    { "state", SoundAction::Type::State },
    { "switch", SoundAction::Type::Switch },
    { "parameter", SoundAction::Type::Parameter },
    { "reset_parameter", SoundAction::Type::ResetParameter },
  };
  SoundAction action;
  action.type = kTypes.at( json["do"].asString() );
  if ( json.isMember( "node" ) ) {
    action.node = FindName( _nodeNames, json["node"].asString() );
  }
  action.everywhere = json["everywhere"].asBool();
  for ( const Json::Value& node : json["except"] ) {
    action.except.push_back( FindName( _nodeNames, node.asString() ) );
  }
  switch ( action.type ) {
    case SoundAction::Type::State:
      action.group = FindName( _stateNames, json["group"].asString() );
      action.value = SoundId( json["value"].asString() );
      break;
    case SoundAction::Type::Switch:
      action.group = SoundId( json["group"].asString() );
      action.value = SoundId( json["value"].asString() );
      break;
    case SoundAction::Type::Parameter:
    case SoundAction::Type::ResetParameter:
      action.group = SoundId( json["parameter"].asString() );
      action.amount = json["value"].asFloat();
      break;
    case SoundAction::Type::Pitch:
      action.amount = json["pitch"].asFloat();
      break;
    default:
      break;
  }
  action.fade = MillisecondsToSamples( json["fade_ms"] );
  action.shape = ShapeFromName( json["curve"].asString() );
  action.delay = MillisecondsToSamples( json["delay_ms"] );
  action.probability = json.get( "probability", 100.f ).asFloat();
  return action;
}

bool SoundBank::Load( const std::string& folder )
{
  if ( !LoadSounds( folder + "/sounds.bin" ) ) {
    return false;
  }

  Json::Value bank;
  Json::Reader reader;
  std::ifstream file( folder + "/bank.json" );
  if ( !file || !reader.parse( file, bank, false ) ) {
    LOG_ERROR( "SoundBank.Load", "Can't read bank.json: %s", reader.getFormattedErrorMessages().c_str() );
    return false;
  }

  const Json::Value& root = bank;
  const Json::Value& nodeList = root["nodes"];
  const Json::Value& busList = root["buses"];
  const Json::Value& stateList = root["states"];
  const auto nodeNames = nodeList.getMemberNames();
  const auto busNames = busList.getMemberNames();
  for ( const std::string& name : nodeNames ) {
    const int index = static_cast<int>( _nodeNames.size() );
    _nodeNames.emplace( name, index );
  }
  for ( const std::string& name : busNames ) {
    const int index = static_cast<int>( _busNames.size() );
    _busNames.emplace( name, index );
  }
  for ( const std::string& name : stateList.getMemberNames() ) {
    _stateNames.emplace( name, static_cast<int>( stateGroups.size() ) );
    stateGroups.push_back( { SoundId( name ), MillisecondsToSamples( stateList[name]["fade_ms"] ) } );
  }

  const Json::Value& filterList = root["filters"];
  for ( const std::string& name : filterList.getMemberNames() ) {
    _filters.emplace( name, FilterConfig{ filterList[name]["type"].asString(), filterList[name] } );
  }

  const Json::Value& parameterList = root["parameters"];
  for ( const std::string& name : parameterList.getMemberNames() ) {
    const Json::Value& json = parameterList[name];
    const std::string smoothing = json["smoothing"].asString();
    SoundParameter parameter;
    parameter.defaultValue = json["default"].asFloat();
    if ( smoothing == "slew" ) {
      parameter.smoothing = SoundParameter::Smoothing::Slew;
    } else if ( smoothing == "filter" ) {
      parameter.smoothing = SoundParameter::Smoothing::Filter;
    }
    parameter.up = json["up"].asFloat();
    parameter.down = json["down"].asFloat();
    parameters.emplace( SoundId( name ), parameter );
  }

  const Json::Value& switchList = root["switches"];
  for ( const std::string& name : switchList.getMemberNames() ) {
    ParameterSwitch parameterSwitch;
    parameterSwitch.parameter = SoundId( switchList[name]["parameter"].asString() );
    for ( const Json::Value& point : switchList[name]["points"] ) {
      parameterSwitch.points.emplace_back( point[0].asFloat(), SoundId( point[1].asString() ) );
    }
    switches.emplace( SoundId( name ), std::move( parameterSwitch ) );
  }

  buses.resize( busNames.size() );
  for ( size_t i = 0; i < busNames.size(); ++i ) {
    LoadBus( busList[busNames[i]], buses[i] );
  }
  nodes.resize( nodeNames.size() );
  for ( size_t i = 0; i < nodeNames.size(); ++i ) {
    LoadNode( nodeList[nodeNames[i]], nodes[i] );
  }

  const Json::Value& eventList = root["events"];
  for ( const std::string& name : eventList.getMemberNames() ) {
    std::vector<SoundAction>& actions = events[SoundId( name )];
    for ( const Json::Value& json : eventList[name] ) {
      actions.push_back( LoadAction( json ) );
    }
  }
  LOG_INFO( "SoundBank.Load", "Loaded %zu events, %zu nodes, %zu sounds", events.size(), nodes.size(), _sounds.size() );
  return true;
}

} // AudioEngine
} // Anki
