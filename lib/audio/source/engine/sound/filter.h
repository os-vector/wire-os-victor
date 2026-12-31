#ifndef __AnkiAudio_Filter_H__
#define __AnkiAudio_Filter_H__

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Anki {
namespace AudioEngine {

struct FilterConfig;

class Filter {
public:
  virtual ~Filter() {}

  virtual void Process( float* samples, size_t count ) = 0;
  virtual uint32_t GetTail() const { return 0; }

  static std::unique_ptr<Filter> Create( const FilterConfig& config );
};

class Biquad : public Filter {
public:
  void Set( const std::string& type, float frequency, float q, float gain );
  void SetLowpass( float amount );
  void SetHighpass( float amount );
  void Process( float* samples, size_t count ) override;

private:
  void SetCoefficients( double b0, double b1, double b2, double a0, double a1, double a2 );

  bool _enabled = false;
  float _amount = 0.f;
  float _b0 = 1.f;
  float _b1 = 0.f;
  float _b2 = 0.f;
  float _a1 = 0.f;
  float _a2 = 0.f;
  float _z1 = 0.f;
  float _z2 = 0.f;
};

class FilterChain {
public:
  void Create( const std::vector<const FilterConfig*>& configs );
  void Process( float* samples, size_t count );
  uint32_t GetTail() const;
  bool IsEmpty() const { return _filters.empty(); }

private:
  std::vector<std::unique_ptr<Filter>> _filters;
};

} // AudioEngine
} // Anki

#endif // __AnkiAudio_Filter_H__
