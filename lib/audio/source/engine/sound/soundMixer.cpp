#include "engine/sound/soundMixer.h"
#include "util/logging/logging.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

#define LOG_CHANNEL "Audio"

namespace Anki {
namespace AudioEngine {

constexpr uint32_t SoundMixer::kBlockSize;

namespace {

constexpr uint32_t kRunning = UINT32_MAX;
constexpr float kSilentGain = 0.00001f;
constexpr float kSilentVolume = -200.f;
constexpr uint32_t kStreamChunk = 512;

float GainToDecibels( float gain )
{
  return ( gain > 0.f ) ? std::max( 20.f * std::log10( gain ), kSilentVolume ) : kSilentVolume;
}

float LevelToDecibels( float level )
{
  if ( level <= 0.f ) {
    return ( level <= -1.f ) ? kSilentVolume : 20.f * std::log10( 1.f + level );
  }
  return -20.f * std::log10( 1.f - std::min( level, 0.9999f ) );
}

void Prefetch( const SoundData& sound )
{
  static const uintptr_t kPageMask = sysconf( _SC_PAGESIZE ) - 1;
  const uintptr_t start = reinterpret_cast<uintptr_t>( sound.data ) & ~kPageMask;
  const uintptr_t end = reinterpret_cast<uintptr_t>( sound.data ) + sound.size;
  madvise( reinterpret_cast<void*>( start ), end - start, MADV_WILLNEED );
}

} // namespace

float SoundMixer::Fade::GetValue() const
{
  if ( IsDone() ) {
    return to;
  }
  const float progress = static_cast<float>( position ) / length;
  if ( to < from ) {
    return to + ( from - to ) * ApplyShape( shape, 1.f - progress );
  }
  return from + ( to - from ) * ApplyShape( shape, progress );
}

void SoundMixer::Fade::Start( float target, uint32_t fadeLength, CurveShape fadeShape )
{
  from = GetValue();
  to = target;
  position = 0;
  length = fadeLength;
  shape = fadeShape;
}

SoundMixer::SoundMixer( const SoundBank& bank )
: _bank( bank )
, _states( bank.stateGroups.size() )
, _buses( bank.buses.size() )
{
  std::vector<std::pair<int, int>> depths;
  for ( size_t i = 0; i < bank.buses.size(); ++i ) {
    _buses[i].filters.Create( bank.buses[i].filters );
    _buses[i].ducks.resize( bank.buses[i].ducks.size() );
    int depth = 0;
    for ( int parent = bank.buses[i].parent; parent != kNone; parent = bank.buses[parent].parent ) {
      ++depth;
    }
    depths.emplace_back( -depth, static_cast<int>( i ) );
  }
  std::sort( depths.begin(), depths.end() );
  int rootBus = kNone;
  for ( const auto& entry : depths ) {
    _busOrder.push_back( entry.second );
    if ( entry.first == 0 && rootBus == kNone ) {
      rootBus = entry.second;
    }
  }

  for ( const SoundNode& node : bank.nodes ) {
    const SoundNode* owner = &node;
    while ( owner->bus == kNone && owner->parent != kNone ) {
      owner = &bank.nodes[owner->parent];
    }
    _nodeBuses.push_back( ( owner->bus != kNone ) ? owner->bus : rootBus );
  }

  for ( const auto& entry : bank.parameters ) {
    const float value = entry.second.defaultValue;
    ParameterValue global{ static_cast<AudioGameObject>( kInvalidAudioGameObject ), kInvalidAudioPlayingId, {}, value,
                           false };
    global.fade.from = value;
    global.fade.to = value;
    _parameters[entry.first].push_back( global );
  }
}

SoundMixer::~SoundMixer()
{
  for ( auto& instance : _instances ) {
    CloseVoices( *instance );
  }
}

void SoundMixer::SetStreamFuncs( const OpenStreamFunc& open, const CloseStreamFunc& close )
{
  Enqueue( [this, open, close] {
    _openStream = open;
    _closeStream = close;
  } );
}

void SoundMixer::SetRandomSeed( uint32_t seed )
{
  Enqueue( [this, seed] {
    _random.seed( seed );
  } );
}

void SoundMixer::PostEvent( AudioEventId eventId, AudioGameObject gameObject, AudioPlayingId playingId,
                            DoneFunc&& done )
{
  const auto playback = std::make_shared<Playback>( Playback{ playingId, gameObject, std::move( done ) } );
  Enqueue( [this, eventId, playback] {
    _playbacks.push_back( playback );
    for ( const SoundAction& action : *_bank.FindEvent( eventId ) ) {
      if ( action.delay > 0 ) {
        _actions.push_back( { &action, playback, action.delay } );
      } else {
        RunAction( action, playback );
      }
    }
  } );
}

void SoundMixer::StopAll( AudioGameObject gameObject )
{
  Enqueue( [this, gameObject] {
    const auto isTarget = [gameObject]( const PlaybackPtr& playback ) {
      return gameObject == static_cast<AudioGameObject>( kInvalidAudioGameObject ) ||
             playback->gameObject == gameObject;
    };
    for ( auto& instance : _instances ) {
      if ( isTarget( instance->playback ) ) {
        StopInstance( *instance, 0, CurveShape::Linear );
      }
    }
    _actions.erase( std::remove_if( _actions.begin(), _actions.end(), [&isTarget]( const PendingAction& pending ) {
      return isTarget( pending.playback );
    } ), _actions.end() );
  } );
}

void SoundMixer::SetParameter( AudioParameterId parameterId, float value, AudioGameObject gameObject,
                               AudioPlayingId playingId, uint32_t fade, CurveShape shape )
{
  Enqueue( [=] {
    ApplyParameter( parameterId, value, gameObject, playingId, fade, shape );
  } );
}

void SoundMixer::SetSwitch( uint32_t group, uint32_t value, AudioGameObject gameObject )
{
  Enqueue( [=] {
    _switches[{ group, gameObject }] = value;
  } );
}

void SoundMixer::SetState( uint32_t group, uint32_t value )
{
  Enqueue( [=] {
    const int index = FindStateGroup( group );
    if ( index != kNone ) {
      ApplyState( index, value );
    }
  } );
}

void SoundMixer::Enqueue( Command&& command )
{
  std::lock_guard<std::mutex> lock{ _commandMutex };
  _pending.push_back( std::move( command ) );
}

void SoundMixer::Commit()
{
  std::lock_guard<std::mutex> lock{ _commandMutex };
  _committed.insert( _committed.end(), std::make_move_iterator( _pending.begin() ),
                     std::make_move_iterator( _pending.end() ) );
  _pending.clear();
}

void SoundMixer::RunCommands()
{
  {
    std::lock_guard<std::mutex> lock{ _commandMutex };
    std::swap( _committed, _running );
  }
  for ( const Command& command : _running ) {
    command();
  }
  _running.clear();
}

void SoundMixer::RunPendingActions()
{
  std::vector<PendingAction> due;
  for ( auto it = _actions.begin(); it != _actions.end(); ) {
    if ( it->delay <= kBlockSize ) {
      due.push_back( *it );
      it = _actions.erase( it );
    } else {
      it->delay -= kBlockSize;
      ++it;
    }
  }
  for ( const PendingAction& pending : due ) {
    RunAction( *pending.action, pending.playback );
  }
}

void SoundMixer::RunAction( const SoundAction& action, const PlaybackPtr& playback )
{
  const AudioGameObject gameObject = playback->gameObject;
  switch ( action.type ) {
    case SoundAction::Type::Play:
    {
      if ( std::uniform_real_distribution<float>( 0.f, 100.f )( _random ) >= action.probability ) {
        break;
      }
      InstancePtr instance = StartInstance( action.node, nullptr, playback );
      if ( instance != nullptr ) {
        if ( action.fade > 0 ) {
          instance->fade.to = 0.f;
          instance->fade.Start( 1.f, action.fade, action.shape );
        }
        _instances.push_back( std::move( instance ) );
      }
      break;
    }
    case SoundAction::Type::Stop:
      ForEachMatch( action, gameObject, [this, &action]( Instance& instance ) {
        StopInstance( instance, action.fade, action.shape );
      } );
      break;
    case SoundAction::Type::StopAll:
      for ( auto& instance : _instances ) {
        const bool isExcepted = std::any_of( action.except.begin(), action.except.end(), [&]( int node ) {
          return IsInside( instance->node, node );
        } );
        if ( !isExcepted && instance->playback->gameObject == gameObject ) {
          StopInstance( *instance, action.fade, action.shape );
        }
      }
      break;
    case SoundAction::Type::Pause:
    case SoundAction::Type::Resume:
    {
      const bool pause = ( action.type == SoundAction::Type::Pause );
      ForEachMatch( action, gameObject, [pause, &action]( Instance& instance ) {
        instance.paused = pause;
        instance.pauseFade.Start( pause ? 0.f : 1.f, std::max( action.fade, kBlockSize ), action.shape );
      } );
      break;
    }
    case SoundAction::Type::Pitch:
    {
      const AudioGameObject target = action.everywhere ? static_cast<AudioGameObject>( kInvalidAudioGameObject )
                                                       : gameObject;
      auto it = std::find_if( _pitchFades.begin(), _pitchFades.end(), [&]( const PitchFade& pitch ) {
        return pitch.node == action.node && pitch.gameObject == target;
      } );
      if ( it == _pitchFades.end() ) {
        it = _pitchFades.insert( it, PitchFade{ action.node, target, {} } );
        it->fade.to = 0.f;
      }
      it->fade.Start( action.amount, action.fade, action.shape );
      break;
    }
    case SoundAction::Type::ResetPlaylist:
      _playlists.erase( action.node );
      break;
    case SoundAction::Type::State:
      ApplyState( static_cast<int>( action.group ), action.value );
      break;
    case SoundAction::Type::Switch:
      _switches[{ action.group, gameObject }] = action.value;
      break;
    case SoundAction::Type::Parameter:
      ApplyParameter( action.group, action.amount, gameObject, kInvalidAudioPlayingId, action.fade, action.shape );
      break;
    case SoundAction::Type::ResetParameter:
      ResetParameter( action.group, gameObject, action.everywhere );
      break;
  }
}

bool SoundMixer::IsInside( int node, int ancestor ) const
{
  while ( node != kNone && node != ancestor ) {
    node = _bank.nodes[node].parent;
  }
  return node != kNone;
}

template <class Func>
void SoundMixer::MatchInstance( Instance& instance, const SoundAction& action, AudioGameObject gameObject, Func&& func )
{
  if ( !action.everywhere && instance.playback->gameObject != gameObject ) {
    return;
  }
  if ( IsInside( instance.node, action.node ) ) {
    func( instance );
    return;
  }
  for ( auto& child : instance.children ) {
    MatchInstance( *child, action, gameObject, func );
  }
}

template <class Func>
void SoundMixer::ForEachMatch( const SoundAction& action, AudioGameObject gameObject, Func&& func )
{
  for ( auto& instance : _instances ) {
    MatchInstance( *instance, action, gameObject, func );
  }
}

template <class Func>
void SoundMixer::ForEachVoice( std::vector<InstancePtr>& instances, Func&& func )
{
  for ( auto& instance : instances ) {
    if ( instance->stopping ) {
      continue;
    }
    if ( instance->voice != nullptr ) {
      func( *instance );
    }
    ForEachVoice( instance->children, func );
  }
}

void SoundMixer::StopInstance( Instance& instance, uint32_t fade, CurveShape shape )
{
  if ( instance.stopping && instance.fade.length - instance.fade.position <= fade ) {
    return;
  }
  instance.stopping = true;
  instance.fade.Start( 0.f, std::max( fade, kBlockSize ), shape );
  if ( instance.parent != nullptr ) {
    instance.parent->sequenceDone = true;
  }
}

SoundMixer::InstancePtr SoundMixer::StartInstance( int nodeIndex, Instance* parent, const PlaybackPtr& playback )
{
  const SoundNode& node = _bank.nodes[nodeIndex];
  auto instance = std::make_unique<Instance>();
  instance->node = nodeIndex;
  instance->parent = parent;
  instance->playback = playback;
  instance->delay = node.delay;
  instance->age = ++_age;

  const auto addChild = [&]( int item ) {
    InstancePtr child = StartInstance( item, instance.get(), playback );
    if ( child != nullptr ) {
      instance->children.push_back( std::move( child ) );
    }
  };

  switch ( node.type ) {
    case SoundNode::Type::Sound:
      return StartVoice( *instance ) ? std::move( instance ) : nullptr;
    case SoundNode::Type::Group:
      for ( const int item : node.items ) {
        addChild( item );
      }
      break;
    case SoundNode::Type::Switch:
      instance->switchValue = ReadSwitch( node, *playback );
      StartCase( *instance );
      if ( node.live ) {
        return instance;
      }
      break;
    case SoundNode::Type::Random:
    case SoundNode::Type::Sequence:
      if ( node.items.empty() ) {
        return nullptr;
      }
      if ( node.continuous ) {
        return instance;
      }
      if ( node.type == SoundNode::Type::Random ) {
        addChild( PickItem( nodeIndex ) );
      } else {
        addChild( node.items[_playlists[nodeIndex].next++ % node.items.size()] );
      }
      break;
  }
  return instance->children.empty() ? nullptr : std::move( instance );
}

void SoundMixer::StartCase( Instance& instance )
{
  const SoundNode& node = _bank.nodes[instance.node];
  const auto it = node.cases.find( instance.switchValue );
  if ( it == node.cases.end() ) {
    return;
  }
  for ( const int item : it->second ) {
    InstancePtr child = StartInstance( item, &instance, instance.playback );
    if ( child != nullptr ) {
      instance.children.push_back( std::move( child ) );
    }
  }
}

void SoundMixer::UpdateLiveSwitch( Instance& instance )
{
  const SoundNode& node = _bank.nodes[instance.node];
  const uint32_t value = ReadSwitch( node, *instance.playback );
  if ( value == instance.switchValue ) {
    return;
  }
  instance.switchValue = value;
  for ( auto& child : instance.children ) {
    StopInstance( *child, node.fadeOut, CurveShape::Linear );
  }
  const size_t firstNew = instance.children.size();
  StartCase( instance );
  for ( size_t i = firstNew; i < instance.children.size() && node.fadeIn > 0; ++i ) {
    instance.children[i]->fade.to = 0.f;
    instance.children[i]->fade.Start( 1.f, node.fadeIn, CurveShape::Linear );
  }
}

int SoundMixer::PickItem( int nodeIndex )
{
  const SoundNode& node = _bank.nodes[nodeIndex];
  const int count = static_cast<int>( node.items.size() );
  PlaylistState& playlist = _playlists[nodeIndex];
  playlist.played.resize( count, false );
  if ( node.shuffle && std::all_of( playlist.played.begin(), playlist.played.end(), []( bool p ) { return p; } ) ) {
    playlist.played.assign( count, false );
  }

  const size_t avoid = std::min<size_t>( node.avoidRepeats, count - 1 );
  while ( playlist.recent.size() > avoid ) {
    playlist.recent.pop_front();
  }

  std::vector<float> weights;
  float total = 0.f;
  while ( total <= 0.f ) {
    weights.assign( count, 0.f );
    for ( int i = 0; i < count; ++i ) {
      const bool isRecent = std::find( playlist.recent.begin(), playlist.recent.end(), i ) != playlist.recent.end();
      if ( !isRecent && !( node.shuffle && playlist.played[i] ) ) {
        weights[i] = node.weights[i];
        total += node.weights[i];
      }
    }
    if ( total <= 0.f ) {
      if ( playlist.recent.empty() ) {
        break;
      }
      playlist.recent.pop_front();
    }
  }

  float target = std::uniform_real_distribution<float>( 0.f, total )( _random );
  int picked = count - 1;
  for ( int i = 0; i < count; ++i ) {
    if ( weights[i] > 0.f ) {
      picked = i;
      if ( target < weights[i] ) {
        break;
      }
      target -= weights[i];
    }
  }
  playlist.played[picked] = true;
  playlist.recent.push_back( picked );
  return node.items[picked];
}

float SoundMixer::GetPriority( int node ) const
{
  while ( !_bank.nodes[node].hasPriority && _bank.nodes[node].parent != kNone ) {
    node = _bank.nodes[node].parent;
  }
  return _bank.nodes[node].priority;
}

bool SoundMixer::MakeRoom( const Instance& instance )
{
  const Instance* root = &instance;
  while ( root->parent != nullptr ) {
    root = root->parent;
  }
  const float priority = GetPriority( instance.node );

  for ( int limited = instance.node; limited != kNone; limited = _bank.nodes[limited].parent ) {
    const SoundNode& node = _bank.nodes[limited];
    if ( node.limit > 0 ) {
      std::vector<Instance*> rivals;
      ForEachVoice( _instances, [&]( Instance& other ) {
        const bool isSameObject = ( other.playback->gameObject == instance.playback->gameObject );
        if ( ( node.limitIsShared || isSameObject ) && IsInside( other.node, limited ) ) {
          rivals.push_back( &other );
        }
      } );
      rivals.erase( std::remove_if( rivals.begin(), rivals.end(), [root]( const Instance* other ) {
        while ( other->parent != nullptr ) {
          other = other->parent;
        }
        return other == root;
      } ), rivals.end() );

      if ( rivals.size() >= node.limit ) {
        Instance* victim = *std::min_element( rivals.begin(), rivals.end(), [this]( const Instance* a,
                                                                                    const Instance* b ) {
          const float priorityA = GetPriority( a->node );
          const float priorityB = GetPriority( b->node );
          return ( priorityA != priorityB ) ? ( priorityA < priorityB ) : ( a->age < b->age );
        } );
        const float victimPriority = GetPriority( victim->node );
        if ( victimPriority > priority || ( victimPriority == priority && node.limitKeepsOldest ) ) {
          return false;
        }
        while ( victim->parent != nullptr && _bank.nodes[victim->parent->node].continuous ) {
          victim = victim->parent;
        }
        StopInstance( *victim, 0, CurveShape::Linear );
      }
    }
    if ( node.ignoresParentLimit ) {
      break;
    }
  }
  return true;
}

bool SoundMixer::StartVoice( Instance& instance )
{
  const SoundNode& node = _bank.nodes[instance.node];
  if ( !MakeRoom( instance ) ) {
    return false;
  }

  auto voice = std::make_unique<Voice>();
  voice->loopsLeft = node.loops;
  if ( node.stream != kNone ) {
    voice->stream = _openStream( static_cast<uint8_t>( node.stream ) );
    if ( voice->stream == nullptr ) {
      return false;
    }
  } else if ( node.sound != nullptr ) {
    Prefetch( *node.sound );
  } else if ( node.silence == 0 ) {
    return false;
  }

  const auto roll = [this]( const std::pair<float, float>& range ) {
    return ( range.first < range.second ) ? std::uniform_real_distribution<float>( range.first, range.second )( _random )
                                          : range.first;
  };
  bool hasFilters = false;
  for ( int i = instance.node; i != kNone; i = _bank.nodes[i].parent ) {
    const SoundNode& owner = _bank.nodes[i];
    voice->volume += owner.volume + roll( owner.volumeRandom );
    voice->pitch += owner.pitch + roll( owner.pitchRandom );
    if ( !hasFilters && !owner.filters.empty() ) {
      voice->filters.Create( owner.filters );
      hasFilters = true;
    }
  }
  instance.voice = std::move( voice );
  return true;
}

void SoundMixer::CloseVoices( Instance& instance )
{
  if ( instance.voice != nullptr && instance.voice->stream != nullptr ) {
    _closeStream( static_cast<uint8_t>( _bank.nodes[instance.node].stream ) );
  }
  for ( auto& child : instance.children ) {
    CloseVoices( *child );
  }
}

uint32_t SoundMixer::ProcessInstance( Instance& instance, uint32_t offset, float gainFrom, float gainTo )
{
  if ( instance.paused && instance.pauseFade.IsDone() ) {
    return ( instance.stopping ) ? offset : kRunning;
  }
  if ( instance.delay > 0 ) {
    const uint32_t wait = std::min( instance.delay, kBlockSize - offset );
    instance.delay -= wait;
    offset += wait;
    if ( offset >= kBlockSize ) {
      return ( instance.stopping ) ? offset : kRunning;
    }
  }

  gainFrom *= instance.fade.GetValue() * instance.pauseFade.GetValue();
  instance.fade.Advance( kBlockSize - offset );
  instance.pauseFade.Advance( kBlockSize - offset );
  gainTo *= instance.fade.GetValue() * instance.pauseFade.GetValue();

  uint32_t end;
  if ( instance.voice != nullptr ) {
    end = ProcessVoice( instance, offset, gainFrom, gainTo );
  } else if ( _bank.nodes[instance.node].continuous ) {
    end = ProcessPlaylist( instance, offset, gainFrom, gainTo );
  } else {
    end = ProcessChildren( instance, offset, gainFrom, gainTo );
  }
  if ( end == kRunning && instance.stopping && instance.fade.IsDone() ) {
    return kBlockSize;
  }
  return end;
}

uint32_t SoundMixer::ProcessAll( Instance& instance, uint32_t offset, float gainFrom, float gainTo )
{
  uint32_t end = offset;
  auto& children = instance.children;
  for ( auto& child : children ) {
    const uint32_t childEnd = ProcessInstance( *child, offset, gainFrom, gainTo );
    if ( childEnd != kRunning ) {
      child->finished = true;
      CloseVoices( *child );
      end = std::max( end, childEnd );
    }
  }
  children.erase( std::remove_if( children.begin(), children.end(), []( const InstancePtr& child ) {
    return child->finished;
  } ), children.end() );
  return end;
}

uint32_t SoundMixer::ProcessChildren( Instance& instance, uint32_t offset, float gainFrom, float gainTo )
{
  const SoundNode& node = _bank.nodes[instance.node];
  if ( node.live && !instance.stopping ) {
    UpdateLiveSwitch( instance );
    if ( instance.children.empty() ) {
      return kRunning;
    }
  }
  const uint32_t end = ProcessAll( instance, offset, gainFrom, gainTo );
  return instance.children.empty() ? end : kRunning;
}

bool SoundMixer::StartNextItem( Instance& instance, uint32_t delay )
{
  const SoundNode& node = _bank.nodes[instance.node];
  if ( instance.nextItem >= node.items.size() ) {
    instance.nextItem = 0;
    ++instance.loopsDone;
    if ( node.loops != 0 && instance.loopsDone >= node.loops ) {
      instance.sequenceDone = true;
    }
  }
  if ( instance.sequenceDone ) {
    return false;
  }
  const int item = ( node.type == SoundNode::Type::Random ) ? PickItem( instance.node )
                                                            : node.items[instance.nextItem];
  ++instance.nextItem;
  InstancePtr child = StartInstance( item, &instance, instance.playback );
  if ( child == nullptr ) {
    return false;
  }
  child->delay += delay;
  instance.children.push_back( std::move( child ) );
  return true;
}

uint32_t SoundMixer::GetRemaining( const Instance& instance ) const
{
  if ( instance.voice == nullptr ) {
    return ( instance.children.size() == 1 ) ? GetRemaining( *instance.children[0] ) : kRunning;
  }
  const SoundNode& node = _bank.nodes[instance.node];
  if ( node.sound == nullptr || instance.voice->loopsLeft != 1 ) {
    return kRunning;
  }
  return node.sound->sampleCount - std::min( instance.voice->position, node.sound->sampleCount );
}

uint32_t SoundMixer::ProcessPlaylist( Instance& instance, uint32_t offset, float gainFrom, float gainTo )
{
  using Transition = SoundNode::Transition;
  const SoundNode& node = _bank.nodes[instance.node];
  uint32_t end = ProcessAll( instance, offset, gainFrom, gainTo );

  if ( node.transition == Transition::TriggerRate ) {
    const uint32_t length = std::max( node.transitionLength, kBlockSize );
    if ( !instance.sequenceDone && instance.untilNext < kBlockSize - offset ) {
      if ( StartNextItem( instance, 0 ) ) {
        ProcessInstance( *instance.children.back(), offset + instance.untilNext, gainFrom, gainTo );
      }
      instance.untilNext += length;
    }
    instance.untilNext -= std::min( instance.untilNext, kBlockSize - offset );
    return ( instance.sequenceDone && instance.children.empty() ) ? end : kRunning;
  }

  const bool isCrossfade = ( node.transition == Transition::Crossfade || node.transition == Transition::CrossfadePower );
  if ( isCrossfade && !instance.children.empty() && !instance.sequenceDone ) {
    Instance& current = *instance.children.back();
    const uint32_t remaining = GetRemaining( current );
    if ( remaining <= node.transitionLength + kBlockSize && StartNextItem( instance, 0 ) ) {
      const CurveShape shape =
          ( node.transition == Transition::CrossfadePower ) ? CurveShape::Sine : CurveShape::Linear;
      instance.children[instance.children.size() - 2]->fade.Start( 0.f, remaining, shape );
      instance.children.back()->fade.to = 0.f;
      instance.children.back()->fade.Start( 1.f, remaining, shape );
      return kRunning;
    }
  }

  for ( size_t tries = 0; instance.children.empty() && end < kBlockSize; ++tries ) {
    if ( tries > node.items.size() ) {
      return kRunning;
    }
    const bool isFirst = ( instance.nextItem == 0 && instance.loopsDone == 0 );
    const uint32_t delay = ( node.transition == Transition::Delay && !isFirst ) ? node.transitionLength : 0;
    if ( StartNextItem( instance, delay ) ) {
      end = ProcessAll( instance, end, gainFrom, gainTo );
    } else if ( instance.sequenceDone ) {
      return end;
    }
  }
  return kRunning;
}

float SoundMixer::GetSample( const SoundData& sound, Voice& voice, uint32_t position ) const
{
  const uint32_t block = position / SoundData::kBlockSamples;
  const uint32_t slot = block & 1;
  if ( voice.cachedBlocks[slot] != block ) {
    sound.DecodeBlock( block, voice.cache[slot] );
    voice.cachedBlocks[slot] = block;
  }
  return voice.cache[slot][position % SoundData::kBlockSamples];
}

uint32_t SoundMixer::ReadSound( const SoundNode& node, Voice& voice, float ratio, float* out, uint32_t count )
{
  if ( node.sound == nullptr ) {
    if ( node.loops == 0 ) {
      return count;
    }
    const uint32_t length = std::min( count, node.silence - voice.position );
    voice.position += length;
    return length;
  }

  const SoundData& sound = *node.sound;
  for ( uint32_t i = 0; i < count; ++i ) {
    const bool isLooping = ( voice.loopsLeft != 1 );
    if ( isLooping && voice.position >= sound.loopEnd ) {
      voice.position -= sound.loopEnd - sound.loopStart;
      if ( voice.loopsLeft > 1 ) {
        --voice.loopsLeft;
      }
    }
    if ( voice.position >= sound.sampleCount ) {
      return i;
    }
    float sample = GetSample( sound, voice, voice.position );
    if ( voice.fraction > 0.f ) {
      uint32_t next = voice.position + 1;
      if ( isLooping && next >= sound.loopEnd ) {
        next = sound.loopStart;
      }
      const float nextSample = ( next < sound.sampleCount ) ? GetSample( sound, voice, next ) : 0.f;
      sample += ( nextSample - sample ) * voice.fraction;
    }
    out[i] = sample;
    voice.fraction += ratio;
    const uint32_t whole = static_cast<uint32_t>( voice.fraction );
    voice.position += whole;
    voice.fraction -= whole;
  }
  return count;
}

uint32_t SoundMixer::ReadStream( Voice& voice, float ratio, float* out, uint32_t count )
{
  std::vector<float>& data = voice.streamData;
  data.erase( data.begin(), data.begin() + std::min<size_t>( voice.position, data.size() ) );
  voice.position = 0;

  float step = 0.f;
  while ( true ) {
    step = ratio * voice.stream->GetSampleRate() / kSoundSampleRate;
    const size_t needed = static_cast<size_t>( voice.fraction + step * count ) + 2;
    if ( data.size() >= needed || voice.streamDone ) {
      break;
    }
    const size_t oldSize = data.size();
    data.resize( oldSize + kStreamChunk );
    const size_t got = voice.stream->ReadSamples( data.data() + oldSize, kStreamChunk, voice.streamDone );
    data.resize( oldSize + got );
    if ( got == 0 ) {
      break;
    }
  }

  for ( uint32_t i = 0; i < count; ++i ) {
    if ( voice.position + 1 >= data.size() ) {
      return voice.streamDone ? i : count;
    }
    const float sample = data[voice.position];
    out[i] = sample + ( data[voice.position + 1] - sample ) * voice.fraction;
    voice.fraction += step;
    const uint32_t whole = static_cast<uint32_t>( voice.fraction );
    voice.position += whole;
    voice.fraction -= whole;
  }
  return count;
}

uint32_t SoundMixer::ProcessVoice( Instance& instance, uint32_t offset, float gainFrom, float gainTo )
{
  const SoundNode& node = _bank.nodes[instance.node];
  const AudioGameObject gameObject = instance.playback->gameObject;
  const AudioPlayingId playingId = instance.playback->id;
  Voice& voice = *instance.voice;

  Properties properties;
  properties.volume = voice.volume;
  properties.pitch = voice.pitch;
  const SoundNode* sender = nullptr;
  for ( int i = instance.node; i != kNone; i = _bank.nodes[i].parent ) {
    const SoundNode& owner = _bank.nodes[i];
    properties.lowpass += owner.lowpass;
    properties.highpass += owner.highpass;
    properties.volume += GetStateVolume( owner.states );
    AddCurves( owner.curves, gameObject, playingId, properties );
    if ( sender == nullptr && !owner.sends.empty() ) {
      sender = &owner;
    }
  }
  const float volume = properties.volume;
  const int bus = _nodeBuses[instance.node];
  for ( int i = bus; i != kNone; i = _bank.buses[i].parent ) {
    AddCurves( _bank.buses[i].curves, kInvalidAudioGameObject, kInvalidAudioPlayingId, properties );
  }
  for ( const PitchFade& pitch : _pitchFades ) {
    const bool isTarget = ( pitch.gameObject == gameObject ) ||
                          ( pitch.gameObject == static_cast<AudioGameObject>( kInvalidAudioGameObject ) );
    if ( isTarget && IsInside( instance.node, pitch.node ) ) {
      properties.pitch += pitch.fade.GetValue();
    }
  }

  float samples[kBlockSize] = {};
  uint32_t end = offset;
  if ( !voice.sourceDone ) {
    const float ratio = ( properties.pitch != 0.f ) ? std::exp2( properties.pitch / 1200.f ) : 1.f;
    const uint32_t count = kBlockSize - offset;
    const uint32_t got = ( voice.stream != nullptr ) ? ReadStream( voice, ratio, samples + offset, count )
                                                     : ReadSound( node, voice, ratio, samples + offset, count );
    end += got;
    if ( got < count ) {
      voice.sourceDone = true;
      voice.tail = voice.filters.GetTail();
    }
  }
  if ( voice.sourceDone ) {
    const uint32_t ringing = std::min( voice.tail, kBlockSize - end );
    voice.tail -= ringing;
    end += ringing;
  }

  voice.lowpass.SetLowpass( properties.lowpass );
  voice.highpass.SetHighpass( properties.highpass );
  voice.filters.Process( samples, kBlockSize );
  voice.lowpass.Process( samples, kBlockSize );
  voice.highpass.Process( samples, kBlockSize );

  const float gain = DecibelsToGain( volume );
  gainFrom *= voice.hasGain ? voice.gain : gain;
  gainTo *= gain;
  voice.gain = gain;
  voice.hasGain = true;
  MixInto( bus, samples, offset, end - offset, gainFrom, gainTo );
  if ( sender != nullptr ) {
    for ( const auto& send : sender->sends ) {
      MixInto( send.first, samples, offset, end - offset, gainFrom * send.second, gainTo * send.second );
    }
  }
  return ( voice.sourceDone && voice.tail == 0 ) ? end : kRunning;
}

int SoundMixer::FindStateGroup( uint32_t group ) const
{
  for ( size_t i = 0; i < _bank.stateGroups.size(); ++i ) {
    if ( _bank.stateGroups[i].id == group ) {
      return static_cast<int>( i );
    }
  }
  return kNone;
}

void SoundMixer::ApplyState( int group, uint32_t value )
{
  StateValue& state = _states[group];
  if ( state.current != value ) {
    state.previous = state.current;
    state.current = value;
    state.fade.to = 0.f;
    state.fade.position = state.fade.length;
    state.fade.Start( 1.f, _bank.stateGroups[group].fade, CurveShape::Linear );
  }
}

float SoundMixer::GetStateVolume( const std::vector<StateVolumes>& states ) const
{
  float volume = 0.f;
  for ( const StateVolumes& entry : states ) {
    const StateValue& state = _states[entry.stateGroup];
    const auto find = [&entry]( uint32_t value ) {
      const auto it = entry.volumes.find( value );
      return ( it != entry.volumes.end() ) ? it->second : 0.f;
    };
    if ( state.fade.IsDone() ) {
      volume += find( state.current );
    } else {
      const float previous = DecibelsToGain( find( state.previous ) );
      const float gain = previous + ( DecibelsToGain( find( state.current ) ) - previous ) * state.fade.GetValue();
      volume += GainToDecibels( gain );
    }
  }
  return volume;
}

void SoundMixer::ApplyParameter( AudioParameterId parameterId, float value, AudioGameObject gameObject,
                                 AudioPlayingId playingId, uint32_t fade, CurveShape shape )
{
  const auto config = _bank.parameters.find( parameterId );
  if ( config == _bank.parameters.end() ) {
    return;
  }
  auto& values = _parameters[parameterId];
  auto it = std::find_if( values.begin(), values.end(), [=]( const ParameterValue& entry ) {
    return entry.gameObject == gameObject && entry.playingId == playingId;
  } );
  if ( it == values.end() ) {
    const float current = ReadParameter( parameterId, gameObject, playingId );
    it = values.insert( it, ParameterValue{ gameObject, playingId, {}, current, false } );
    it->fade.to = current;
  }
  it->resetting = false;
  it->fade.Start( value, fade, shape );
  if ( fade == 0 && config->second.smoothing == SoundParameter::Smoothing::None ) {
    it->current = value;
  }
}

void SoundMixer::ResetParameter( AudioParameterId parameterId, AudioGameObject gameObject, bool everywhere )
{
  const auto config = _bank.parameters.find( parameterId );
  if ( config == _bank.parameters.end() ) {
    return;
  }
  for ( ParameterValue& entry : _parameters[parameterId] ) {
    if ( everywhere || entry.gameObject == gameObject ) {
      entry.fade.Start( config->second.defaultValue, 0, CurveShape::Linear );
      entry.resetting = true;
    }
  }
}

float SoundMixer::ReadParameter( AudioParameterId parameterId, AudioGameObject gameObject,
                                 AudioPlayingId playingId ) const
{
  const auto it = _parameters.find( parameterId );
  if ( it == _parameters.end() ) {
    return 0.f;
  }
  float objectValue = it->second.front().current;
  for ( const ParameterValue& entry : it->second ) {
    if ( entry.playingId != kInvalidAudioPlayingId ) {
      if ( entry.playingId == playingId ) {
        return entry.current;
      }
    } else if ( entry.gameObject == gameObject ) {
      objectValue = entry.current;
    }
  }
  return objectValue;
}

void SoundMixer::AdvanceParameters()
{
  constexpr float kBlockTime = static_cast<float>( kBlockSize ) / kSoundSampleRate;
  constexpr float kFilterRate = 2.3026f;
  for ( auto& entry : _parameters ) {
    const SoundParameter& config = _bank.parameters.at( entry.first );
    auto& values = entry.second;
    for ( ParameterValue& value : values ) {
      value.fade.Advance( kBlockSize );
      const float difference = value.fade.GetValue() - value.current;
      const float speed = ( difference > 0.f ) ? config.up : config.down;
      if ( config.smoothing == SoundParameter::Smoothing::Slew ) {
        value.current += std::max( -speed * kBlockTime, std::min( speed * kBlockTime, difference ) );
      } else if ( config.smoothing == SoundParameter::Smoothing::Filter && speed > 0.f ) {
        value.current += difference * ( 1.f - std::exp( -kBlockTime * kFilterRate / speed ) );
      } else {
        value.current += difference;
      }
    }
    values.erase( std::remove_if( values.begin() + 1, values.end(), []( const ParameterValue& value ) {
      return value.resetting && std::abs( value.fade.GetValue() - value.current ) < 0.001f;
    } ), values.end() );
  }
  for ( PitchFade& pitch : _pitchFades ) {
    pitch.fade.Advance( kBlockSize );
  }
  for ( StateValue& state : _states ) {
    state.fade.Advance( kBlockSize );
  }
}

uint32_t SoundMixer::ReadSwitch( const SoundNode& node, const Playback& playback ) const
{
  uint32_t value = 0;
  if ( node.isState ) {
    const int group = FindStateGroup( node.switchGroup );
    value = ( group != kNone ) ? _states[group].current : 0;
  } else {
    const auto driven = _bank.switches.find( node.switchGroup );
    if ( driven != _bank.switches.end() ) {
      const float parameter = ReadParameter( driven->second.parameter, playback.gameObject, playback.id );
      for ( const auto& point : driven->second.points ) {
        if ( parameter >= point.first ) {
          value = point.second;
        }
      }
    } else {
      auto it = _switches.find( { node.switchGroup, playback.gameObject } );
      if ( it == _switches.end() ) {
        it = _switches.find( { node.switchGroup, static_cast<AudioGameObject>( kInvalidAudioGameObject ) } );
      }
      value = ( it != _switches.end() ) ? it->second : 0;
    }
  }
  return ( node.cases.count( value ) != 0 ) ? value : node.defaultCase;
}

void SoundMixer::AddCurves( const std::vector<Curve>& curves, AudioGameObject gameObject, AudioPlayingId playingId,
                            Properties& properties ) const
{
  for ( const Curve& curve : curves ) {
    const float value = curve.Evaluate( ReadParameter( curve.parameter, gameObject, playingId ) );
    switch ( curve.property ) {
      case Curve::Property::Level:
        properties.volume += LevelToDecibels( value );
        break;
      case Curve::Property::Pitch:
        properties.pitch += value;
        break;
      case Curve::Property::Lowpass:
        properties.lowpass += value;
        break;
      case Curve::Property::Highpass:
        properties.highpass += value;
        break;
    }
  }
}

void SoundMixer::MixInto( int busIndex, const float* samples, uint32_t offset, uint32_t count, float gainFrom,
                          float gainTo )
{
  if ( gainFrom < kSilentGain && gainTo < kSilentGain ) {
    return;
  }
  BusState& bus = _buses[busIndex];
  if ( !bus.hasInput ) {
    memset( bus.samples, 0, sizeof( bus.samples ) );
    bus.hasInput = true;
  }
  const float step = ( gainTo - gainFrom ) / kBlockSize;
  for ( uint32_t i = offset; i < offset + count; ++i ) {
    bus.samples[i] += samples[i] * ( gainFrom + step * i );
  }
}

void SoundMixer::UpdateDucks()
{
  for ( BusState& bus : _buses ) {
    bus.duckGain = 1.f;
  }
  for ( size_t i = 0; i < _buses.size(); ++i ) {
    BusState& bus = _buses[i];
    for ( size_t d = 0; d < bus.ducks.size(); ++d ) {
      const SoundBus::Duck& config = _bank.buses[i].ducks[d];
      Fade& fade = bus.ducks[d];
      const bool isActive = ( bus.sinceInput <= config.hold );
      const float target = isActive ? DecibelsToGain( config.volume ) : 1.f;
      if ( fade.to != target ) {
        fade.Start( target, isActive ? config.fadeOut : config.fadeIn, config.shape );
      }
      fade.Advance( kBlockSize );
      BusState& ducked = _buses[config.bus];
      ducked.duckGain = std::min( ducked.duckGain, fade.GetValue() );
    }
  }
}

float SoundMixer::GetBusVolume( int bus ) const
{
  Properties properties;
  AddCurves( _bank.buses[bus].curves, kInvalidAudioGameObject, kInvalidAudioPlayingId, properties );
  return _bank.buses[bus].volume + GainToDecibels( _buses[bus].duckGain ) + GetStateVolume( _bank.buses[bus].states ) +
         properties.volume;
}

bool SoundMixer::MixBuses( float* out )
{
  bool hasOutput = false;
  for ( const int index : _busOrder ) {
    BusState& bus = _buses[index];
    if ( bus.hasInput ) {
      bus.tail = bus.filters.IsEmpty() ? 0 : bus.filters.GetTail() + kBlockSize;
      bus.sinceInput = 0;
    } else {
      if ( bus.sinceInput < UINT32_MAX - kBlockSize ) {
        bus.sinceInput += kBlockSize;
      }
      if ( bus.tail == 0 ) {
        bus.hasGain = false;
        continue;
      }
      bus.tail -= std::min( bus.tail, kBlockSize );
      memset( bus.samples, 0, sizeof( bus.samples ) );
    }
    bus.hasInput = false;
    bus.filters.Process( bus.samples, kBlockSize );

    const float gain = DecibelsToGain( GetBusVolume( index ) );
    const float gainFrom = bus.hasGain ? bus.gain : gain;
    bus.gain = gain;
    bus.hasGain = true;
    const int parent = _bank.buses[index].parent;
    if ( parent != kNone ) {
      MixInto( parent, bus.samples, 0, kBlockSize, gainFrom, gain );
    } else {
      const float step = ( gain - gainFrom ) / kBlockSize;
      for ( uint32_t i = 0; i < kBlockSize; ++i ) {
        out[i] += bus.samples[i] * ( gainFrom + step * i );
      }
      hasOutput = true;
    }
  }
  return hasOutput;
}

void SoundMixer::Finish()
{
  std::vector<PlaybackPtr> done;
  for ( auto it = _playbacks.begin(); it != _playbacks.end(); ) {
    if ( it->use_count() == 1 ) {
      done.push_back( std::move( *it ) );
      it = _playbacks.erase( it );
    } else {
      ++it;
    }
  }
  for ( const PlaybackPtr& playback : done ) {
    for ( auto& entry : _parameters ) {
      auto& values = entry.second;
      values.erase( std::remove_if( values.begin() + 1, values.end(), [&playback]( const ParameterValue& value ) {
        return value.playingId == playback->id;
      } ), values.end() );
    }
    if ( playback->done != nullptr ) {
      playback->done( playback->id );
    }
  }
}

bool SoundMixer::Render( float* out )
{
  memset( out, 0, kBlockSize * sizeof( float ) );
  RunCommands();
  RunPendingActions();
  AdvanceParameters();
  UpdateDucks();
  for ( size_t i = 0; i < _instances.size(); ++i ) {
    Instance& instance = *_instances[i];
    if ( ProcessInstance( instance, 0, 1.f, 1.f ) != kRunning ) {
      CloseVoices( instance );
      instance.finished = true;
    }
  }
  _instances.erase( std::remove_if( _instances.begin(), _instances.end(), []( const InstancePtr& instance ) {
    return instance->finished;
  } ), _instances.end() );
  const bool hasOutput = MixBuses( out );
  Finish();
  return hasOutput;
}

} // AudioEngine
} // Anki
