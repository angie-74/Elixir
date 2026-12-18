#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <stdint.h>

#define REQUIRE(call) do { SLresult status = (call); if (status != SL_RESULT_SUCCESS) return (__LINE__ << 8) | status; } while (0)

static SLObjectItf object;
static SLObjectItf mix;
static SLObjectItf player;
static SLAndroidSimpleBufferQueueItf queue;
static SLPlayItf play;
static SLint16 silent[960];
static SLuint32 cookie;
static SLuint32 callback_status;

static void on_buffer(SLAndroidSimpleBufferQueueItf self, void* context) {
  SLAndroidSimpleBufferQueueState state;
  const int valid = self == queue && context == &cookie && (*self)->GetState(self, &state) == SL_RESULT_SUCCESS;
  __atomic_store_n(&callback_status, valid ? 1u : 2u, __ATOMIC_RELEASE);
}

SLuint32 prepare(void) {
  callback_status = 0;
  SLuint32 count = 0;
  SLInterfaceID id = 0;
  REQUIRE(slQueryNumSupportedEngineInterfaces(&count));
  REQUIRE(slQuerySupportedEngineInterfaces(0, &id));
  if (!count || id != SL_IID_ENGINE) return __LINE__ << 8;
  REQUIRE(slCreateEngine(&object, 0, 0, 0, 0, 0));
  REQUIRE((*object)->Realize(object, SL_BOOLEAN_FALSE));
  SLEngineItf engine = 0, again = 0;
  REQUIRE((*object)->GetInterface(object, SL_IID_ENGINE, &engine));
  REQUIRE((*object)->GetInterface(object, SL_IID_ENGINE, &again));
  if (!engine || engine != again) return __LINE__ << 8;
  REQUIRE((*engine)->CreateOutputMix(engine, &mix, 0, 0, 0));
  REQUIRE((*mix)->Realize(mix, SL_BOOLEAN_FALSE));
  SLDataLocator_AndroidSimpleBufferQueue locator = { SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, 2 };
  SLDataFormat_PCM pcm = { SL_DATAFORMAT_PCM, 2, SL_SAMPLINGRATE_48, 16, 16,
                           SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT, SL_BYTEORDER_LITTLEENDIAN };
  SLDataSource source = { &locator, &pcm };
  SLDataLocator_OutputMix output = { SL_DATALOCATOR_OUTPUTMIX, mix };
  SLDataSink sink = { &output, 0 };
  const SLInterfaceID ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_VOLUME, SL_IID_ANDROIDCONFIGURATION};
  const SLboolean required[] = {SL_BOOLEAN_TRUE, SL_BOOLEAN_TRUE, SL_BOOLEAN_TRUE};
  REQUIRE((*engine)->CreateAudioPlayer(engine, &player, &source, &sink, 3, ids, required));
  if (output.outputMix != mix) return __LINE__ << 8;
  SLAndroidConfigurationItf config = 0;
  REQUIRE((*player)->GetInterface(player, SL_IID_ANDROIDCONFIGURATION, &config));
  if (!config) return __LINE__ << 8;
  SLDataLocator_IODevice input = { SL_DATALOCATOR_IODEVICE, SL_IODEVICE_AUDIOINPUT, SL_DEFAULTDEVICEID_AUDIOINPUT, 0 };
  SLDataSource mic = { &input, 0 };
  SLDataSink destination = { &locator, &pcm };
  SLObjectItf recorder = 0;
  REQUIRE((*engine)->CreateAudioRecorder(engine, &recorder, &mic, &destination, 1, ids, required));
  REQUIRE((*recorder)->Realize(recorder, SL_BOOLEAN_FALSE));
  SLRecordItf record = 0;
  SLuint32 record_state = 0;
  REQUIRE((*recorder)->GetInterface(recorder, SL_IID_RECORD, &record));
  REQUIRE((*record)->GetRecordState(record, &record_state));
  if (record_state != SL_RECORDSTATE_STOPPED) return __LINE__ << 8;
  return 0;
}

SLuint32 start(void) {
  REQUIRE((*player)->Realize(player, SL_BOOLEAN_FALSE));
  REQUIRE((*player)->GetInterface(player, SL_IID_PLAY, &play));
  REQUIRE((*player)->GetInterface(player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &queue));
  SLAndroidSimpleBufferQueueItf again = 0;
  REQUIRE((*player)->GetInterface(player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &again));
  if (queue != again) return __LINE__ << 8;
  SLVolumeItf volume = 0;
  SLmillibel level = 0;
  REQUIRE((*player)->GetInterface(player, SL_IID_VOLUME, &volume));
  REQUIRE((*volume)->GetVolumeLevel(volume, &level));
  REQUIRE((*queue)->RegisterCallback(queue, on_buffer, &cookie));
  REQUIRE((*queue)->Enqueue(queue, silent, sizeof(silent)));
  REQUIRE((*play)->SetPlayState(play, SL_PLAYSTATE_PLAYING));
  return 0;
}

SLuint32 status(void) {
  return __atomic_load_n(&callback_status, __ATOMIC_ACQUIRE);
}

SLuint32 finish(void) {
  if (queue) (*queue)->RegisterCallback(queue, 0, 0);
  if (player) (*player)->Destroy(player);
  if (mix) (*mix)->Destroy(mix);
  if (object) (*object)->Destroy(object);
  object = mix = player = 0;
  queue = 0;
  play = 0;
  return 0;
}
