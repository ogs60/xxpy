#include <jni.h>
#include <cstdint>
#include <string>

extern "C" {
#include "xiaoxiong.h"
}

namespace {

jstring ConsumeJsonToJString(JNIEnv* env, char* c_json) {
    if (!c_json) {
        return env->NewStringUTF("");
    }
    jstring result = env->NewStringUTF(c_json);
    xx_string_free(c_json);
    return result;
}

} // namespace

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeNew(JNIEnv*, jobject) {
    return reinterpret_cast<jlong>(xx_engine_new());
}

JNIEXPORT void JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeFree(JNIEnv*, jobject, jlong ptr) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (engine) {
        xx_engine_free(engine);
    }
}

JNIEXPORT void JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeReset(JNIEnv*, jobject, jlong ptr) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (engine) {
        xx_engine_reset(engine);
    }
}

JNIEXPORT jint JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeLoadDict(
    JNIEnv* env, jobject, jlong ptr, jstring path) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (!engine || !path) return -1;
    const char* c_path = env->GetStringUTFChars(path, nullptr);
    int32_t loaded = xx_engine_load_dict(engine, c_path);
    env->ReleaseStringUTFChars(path, c_path);
    return static_cast<jint>(loaded);
}

JNIEXPORT jint JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeSetUserDict(
    JNIEnv* env, jobject, jlong ptr, jstring path) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (!engine || !path) return -1;
    const char* c_path = env->GetStringUTFChars(path, nullptr);
    int32_t rc = xx_engine_set_user_dict(engine, c_path);
    env->ReleaseStringUTFChars(path, c_path);
    return static_cast<jint>(rc);
}

JNIEXPORT void JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeSetPageSize(
    JNIEnv*, jobject, jlong ptr, jint page_size) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (engine && page_size > 0) {
        xx_engine_set_page_size(engine, static_cast<uint32_t>(page_size));
    }
}

JNIEXPORT jstring JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeProcessKey(
    JNIEnv* env, jobject, jlong ptr, jint key_kind, jint codepoint) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (!engine) return env->NewStringUTF("");
    char* json = xx_engine_process_key(
        engine, static_cast<uint32_t>(key_kind), static_cast<uint32_t>(codepoint));
    return ConsumeJsonToJString(env, json);
}

JNIEXPORT jstring JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeSelectCandidate(
    JNIEnv* env, jobject, jlong ptr, jint index) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (!engine || index < 0) return env->NewStringUTF("");
    char* json = xx_engine_select_candidate(engine, static_cast<uint32_t>(index));
    return ConsumeJsonToJString(env, json);
}

JNIEXPORT jstring JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeStateJson(
    JNIEnv* env, jobject, jlong ptr) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (!engine) return env->NewStringUTF("");
    return ConsumeJsonToJString(env, xx_engine_state_json(engine));
}

JNIEXPORT void JNICALL
Java_com_xiaoxiong_inputmethod_pinyin_EngineBridge_nativeSetShuangpin(
    JNIEnv*, jobject, jlong ptr, jint scheme) {
    auto* engine = reinterpret_cast<XxEngine*>(ptr);
    if (engine && scheme >= 0) {
        xx_engine_set_shuangpin(engine, static_cast<uint32_t>(scheme));
    }
}

} // extern "C"
