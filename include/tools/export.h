#ifndef LT_EXPORT_H
#define LT_EXPORT_H

#if defined(__GNUC__) || defined(__clang__)
#define LT_PRINTF(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#else
#define LT_PRINTF(fmt_index, first_arg)
#endif

#if defined(LT_STATIC_DEFINE)
#define LT_API
#elif defined(LT_BUILDING_LIBRARY)
#if defined(__GNUC__) || defined(__clang__)
#define LT_API __attribute__((visibility("default")))
#else
#define LT_API
#endif
#else
#define LT_API
#endif

#endif
