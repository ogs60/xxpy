#ifndef XIAOXIONG_CORE_H
#define XIAOXIONG_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PinyinEngine XxEngine;

/* 按键类型常量 */
#define XX_KEY_CHAR           1u
#define XX_KEY_BACKSPACE      2u
#define XX_KEY_SPACE          3u
#define XX_KEY_ENTER          4u
#define XX_KEY_ESCAPE         5u
#define XX_KEY_PAGE_UP        6u
#define XX_KEY_PAGE_DOWN      7u
#define XX_KEY_SELECT_PREV    8u
#define XX_KEY_SELECT_NEXT    9u
#define XX_KEY_TOGGLE_ENGLISH 10u
#define XX_KEY_SELECT_ASSOC   11u

/* 双拼方案常量 */
#define XX_SHUANGPIN_FULL      0u
#define XX_SHUANGPIN_SOGOU     1u

/* 生命周期管理 */
XxEngine* xx_engine_new(void);
XxEngine* xx_engine_new_empty(void);
void xx_engine_free(XxEngine* engine);

/* 从外部 TSV 文件追加词库，成功返回加载条数，失败返回 -1 */
int32_t xx_engine_load_dict(XxEngine* engine, const char* path);

/* 设置并加载持久化用户历史词库文件路径，成功返回 0，失败返回 -1 */
int32_t xx_engine_set_user_dict(XxEngine* engine, const char* path);

/* 重置当前预编辑状态 */
void xx_engine_reset(XxEngine* engine);

/* 只读预判当前状态是否会消费该按键（1=消费，0=透传） */
uint8_t xx_engine_will_consume_key(const XxEngine* engine, uint32_t key_kind, uint32_t codepoint);

/* 处理按键事件并返回 UTF-8 JSON 字符串（需用 xx_string_free 释放） */
char* xx_engine_process_key(XxEngine* engine, uint32_t key_kind, uint32_t codepoint);

/* 获取当前只读状态 JSON（需用 xx_string_free 释放） */
char* xx_engine_state_json(XxEngine* engine);

/* 设置每页候选词数量（如移动端横向候选栏可设为 30） */
void xx_engine_set_page_size(XxEngine* engine, uint32_t page_size);

/* 按当前页内 0-based 索引直接选词，返回 UTF-8 JSON（需用 xx_string_free 释放） */
char* xx_engine_select_candidate(XxEngine* engine, uint32_t index);

/* 配置模糊音开关位掩码（bit0..bit10 对应 zh/z, ch/c, sh/s, an/ang, en/eng, in/ing, ian/iang, uan/uang, n/l, f/h, r/l） */
void xx_engine_set_fuzzy_flags(XxEngine* engine, uint32_t flags);

/* 设置全拼/双拼方案（XX_SHUANGPIN_*） */
void xx_engine_set_shuangpin(XxEngine* engine, uint32_t scheme);
uint32_t xx_engine_get_shuangpin(const XxEngine* engine);

/* 释放由本库分配的 C 字符串 */
void xx_string_free(char* s);

#ifdef __cplusplus
}
#endif

#endif /* XIAOXIONG_CORE_H */
