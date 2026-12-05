/*
 * es_record.c - video recording.
 *
 *   AVI/MJPEG  : written natively, zero dependency, playable everywhere.
 *   MP4        : piped through ffmpeg when it is available (raw BGRA stdin),
 *                falls back to AVI when it is not.
 *   PNG        : frame sequence into a directory.
 *   Stream     : length-framed JPEG packets on stdout, for live agent use.
 */
#include "es.h"

struct EsRecorder {
    int format;
    int width;
    int height;
    double fps;
    int quality;
    int frames;
    int dropped;
    int duplicated;
    unsigned long long bytes;
    unsigned long long start_ms;
    char note[160];

    /* AVI */
    FILE *file;
    WCHAR path[MAX_PATH * 2];
    long long riff_pos;
    long long movi_size_pos;
    long long movi_data_start;
    long long avih_frames_pos;
    long long avih_maxbytes_pos;
    long long strh_length_pos;
    unsigned int max_frame_bytes;
    unsigned int *index_offsets;
    unsigned int *index_sizes;
    int index_cap;

    /* ffmpeg */
    FILE *pipe;
    WCHAR base_path[MAX_PATH * 2];

    /* png sequence */
    WCHAR dir[MAX_PATH * 2];

    EsBuffer last_jpeg;
};

/* ------------------------------------------------------------ AVI helpers */

static void avi_put_u32(FILE *file, unsigned int value)
{
    unsigned char bytes[4];
    bytes[0] = (unsigned char)(value & 0xFF);
    bytes[1] = (unsigned char)((value >> 8) & 0xFF);
    bytes[2] = (unsigned char)((value >> 16) & 0xFF);
    bytes[3] = (unsigned char)((value >> 24) & 0xFF);
    fwrite(bytes, 1, 4, file);
}

static void avi_put_u16(FILE *file, unsigned short value)
{
    unsigned char bytes[2];
    bytes[0] = (unsigned char)(value & 0xFF);
    bytes[1] = (unsigned char)((value >> 8) & 0xFF);
    fwrite(bytes, 1, 2, file);
}

static void avi_put_fourcc(FILE *file, const char *code)
{
    fwrite(code, 1, 4, file);
}

static long long avi_tell(FILE *file)
{
    return _ftelli64(file);
}

static void avi_seek(FILE *file, long long position)
{
    _fseeki64(file, position, SEEK_SET);
}

static void avi_patch_u32(FILE *file, long long position, unsigned int value)
{
    long long current = avi_tell(file);
    avi_seek(file, position);
    avi_put_u32(file, value);
    avi_seek(file, current);
}

static int avi_write_header(EsRecorder *rec)
{
    FILE *file = rec->file;
    int i;

    avi_put_fourcc(file, "RIFF");
    rec->riff_pos = avi_tell(file);
    avi_put_u32(file, 0); /* patched on close */
    avi_put_fourcc(file, "AVI ");

    avi_put_fourcc(file, "LIST");
    {
        long long hdrl_size = avi_tell(file);
        avi_put_u32(file, 0);
        avi_put_fourcc(file, "hdrl");

        avi_put_fourcc(file, "avih");
        avi_put_u32(file, 56);
        avi_put_u32(file, (unsigned int)(rec->fps > 0 ? 1000000.0 / rec->fps : 100000));
        rec->avih_maxbytes_pos = avi_tell(file);
        avi_put_u32(file, 0); /* dwMaxBytesPerSec */
        avi_put_u32(file, 0); /* dwPaddingGranularity */
        avi_put_u32(file, 0x10); /* AVIF_HASINDEX */
        rec->avih_frames_pos = avi_tell(file);
        avi_put_u32(file, 0); /* dwTotalFrames */
        avi_put_u32(file, 0); /* dwInitialFrames */
        avi_put_u32(file, 1); /* dwStreams */
        avi_put_u32(file, (unsigned int)(rec->width * rec->height * 3));
        avi_put_u32(file, (unsigned int)rec->width);
        avi_put_u32(file, (unsigned int)rec->height);
        for (i = 0; i < 4; ++i) avi_put_u32(file, 0);

        avi_put_fourcc(file, "LIST");
        {
            long long strl_size = avi_tell(file);
            avi_put_u32(file, 0);
            avi_put_fourcc(file, "strl");

            avi_put_fourcc(file, "strh");
            avi_put_u32(file, 56);
            avi_put_fourcc(file, "vids");
            avi_put_fourcc(file, "MJPG");
            avi_put_u32(file, 0); /* dwFlags */
            avi_put_u16(file, 0); /* wPriority */
            avi_put_u16(file, 0); /* wLanguage */
            avi_put_u32(file, 0); /* dwInitialFrames */
            avi_put_u32(file, 1); /* dwScale */
            avi_put_u32(file, (unsigned int)(rec->fps > 0 ? (unsigned int)(rec->fps + 0.5) : 1));
            avi_put_u32(file, 0); /* dwStart */
            rec->strh_length_pos = avi_tell(file);
            avi_put_u32(file, 0); /* dwLength */
            avi_put_u32(file, (unsigned int)(rec->width * rec->height * 3));
            avi_put_u32(file, 0xFFFFFFFFu); /* dwQuality */
            avi_put_u32(file, 0); /* dwSampleSize */
            avi_put_u16(file, 0);
            avi_put_u16(file, 0);
            avi_put_u16(file, (unsigned short)rec->width);
            avi_put_u16(file, (unsigned short)rec->height);

            avi_put_fourcc(file, "strf");
            avi_put_u32(file, 40);
            avi_put_u32(file, 40); /* biSize */
            avi_put_u32(file, (unsigned int)rec->width);
            avi_put_u32(file, (unsigned int)rec->height);
            avi_put_u16(file, 1); /* biPlanes */
            avi_put_u16(file, 24); /* biBitCount */
            avi_put_fourcc(file, "MJPG");
            avi_put_u32(file, (unsigned int)(rec->width * rec->height * 3));
            avi_put_u32(file, 0);
            avi_put_u32(file, 0);
            avi_put_u32(file, 0);
            avi_put_u32(file, 0);

            avi_patch_u32(file, strl_size, (unsigned int)(avi_tell(file) - (strl_size + 4)));
        }
        avi_patch_u32(file, hdrl_size, (unsigned int)(avi_tell(file) - (hdrl_size + 4)));
    }

    avi_put_fourcc(file, "LIST");
    rec->movi_size_pos = avi_tell(file);
    avi_put_u32(file, 0);
    avi_put_fourcc(file, "movi");
    rec->movi_data_start = avi_tell(file);
    return 1;
}

static int avi_append_index(EsRecorder *rec, unsigned int offset, unsigned int size)
{
    if (rec->frames >= rec->index_cap) {
        int cap = rec->index_cap ? rec->index_cap * 2 : 1024;
        rec->index_offsets = (unsigned int *)es_xrealloc(
            rec->index_offsets, (size_t)cap * sizeof(unsigned int));
        rec->index_sizes = (unsigned int *)es_xrealloc(
            rec->index_sizes, (size_t)cap * sizeof(unsigned int));
        rec->index_cap = cap;
    }
    rec->index_offsets[rec->frames] = offset;
    rec->index_sizes[rec->frames] = size;
    return 1;
}

static int avi_add_jpeg(EsRecorder *rec, const unsigned char *data, size_t size)
{
    unsigned int offset;
    long long position;
    if (!rec->file) return 0;
    position = avi_tell(rec->file);
    if (position + (long long)size + 16384 > 0x7FFF0000LL) {
        snprintf(rec->note, sizeof(rec->note),
                 "avi size limit reached (2GB); recording stopped");
        return 0;
    }
    offset = (unsigned int)(position - rec->movi_data_start);
    avi_put_fourcc(rec->file, "00dc");
    avi_put_u32(rec->file, (unsigned int)size);
    if (fwrite(data, 1, size, rec->file) != size) return 0;
    if (size & 1) fputc(0, rec->file);
    avi_append_index(rec, offset, (unsigned int)size);
    rec->frames++;
    rec->bytes += size;
    if ((unsigned int)size > rec->max_frame_bytes)
        rec->max_frame_bytes = (unsigned int)size;
    return 1;
}

static int avi_close(EsRecorder *rec)
{
    FILE *file = rec->file;
    long long movi_end, file_end;
    int i;

    if (!file) return 0;
    movi_end = avi_tell(file);
    avi_patch_u32(file, rec->movi_size_pos,
                  (unsigned int)(movi_end - (rec->movi_size_pos + 4)));

    avi_put_fourcc(file, "idx1");
    avi_put_u32(file, (unsigned int)(rec->frames * 16));
    for (i = 0; i < rec->frames; ++i) {
        avi_put_fourcc(file, "00dc");
        avi_put_u32(file, 0x10); /* AVIIF_KEYFRAME */
        avi_put_u32(file, rec->index_offsets[i]);
        avi_put_u32(file, rec->index_sizes[i]);
    }

    file_end = avi_tell(file);
    avi_patch_u32(file, rec->riff_pos, (unsigned int)(file_end - (rec->riff_pos + 4)));
    avi_patch_u32(file, rec->avih_frames_pos, (unsigned int)rec->frames);
    avi_patch_u32(file, rec->avih_maxbytes_pos,
                  (unsigned int)(rec->fps * (double)rec->max_frame_bytes));
    avi_patch_u32(file, rec->strh_length_pos, (unsigned int)rec->frames);

    rec->file = NULL;
    if (fclose(file) != 0) return 0;
    return 1;
}

/* --------------------------------------------------------------- ffmpeg */

static BOOL find_ffmpeg(WCHAR *out, size_t cap)
{
#ifdef _WIN32
    WCHAR exe_dir[MAX_PATH];
    WCHAR candidate[MAX_PATH * 2];
    WCHAR found[MAX_PATH];
    DWORD length;

    length = SearchPathW(NULL, L"ffmpeg.exe", NULL, MAX_PATH, found, NULL);
    if (length > 0 && length < MAX_PATH) {
        wcsncpy(out, found, cap - 1);
        out[cap - 1] = 0;
        return TRUE;
    }
    length = GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
    if (length && length < MAX_PATH) {
        WCHAR *slash = wcsrchr(exe_dir, L'\\');
        if (slash) *slash = 0;
        _snwprintf(candidate, MAX_PATH * 2, L"%s\\ffmpeg.exe", exe_dir);
        candidate[MAX_PATH * 2 - 1] = 0;
        if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
            wcsncpy(out, candidate, cap - 1);
            out[cap - 1] = 0;
            return TRUE;
        }
    }
    return FALSE;
#else
    const char *path = getenv("PATH");
    char buffer[4088];
    char exe[4096];
    if (!path) return FALSE;
    while (*path) {
        const char *colon = strchr(path, ':');
        size_t len = colon ? (size_t)(colon - path) : strlen(path);
        if (len > 0 && len < sizeof(buffer) - 12) {
            memcpy(buffer, path, len);
            buffer[len] = 0;
            snprintf(exe, sizeof(exe), "%s/ffmpeg", buffer);
            if (access(exe, X_OK) == 0) {
                es_utf8_to_wide(CP_UTF8, 0, exe, -1, out, (int)cap);
                return TRUE;
            }
        }
        if (!colon) break;
        path = colon + 1;
    }
    return FALSE;
#endif
}

static FILE *open_ffmpeg_pipe(const WCHAR *ffmpeg, const WCHAR *output, int width,
                              int height, double fps, int quality)
{
    WCHAR command[MAX_PATH * 6];
    int crf = 26 - (quality - 60) / 5;
    if (crf < 16) crf = 16;
    if (crf > 32) crf = 32;
    _snwprintf(command, MAX_PATH * 6,
               L"\"%s\" -hide_banner -loglevel error -y -f rawvideo -pix_fmt bgra "
               L"-s %dx%d -r %.3f -i pipe:0 -an -c:v libx264 -preset veryfast "
               L"-tune zerolatency -crf %d -pix_fmt yuv420p \"%s\"",
               ffmpeg, width, height, fps, crf, output);
    command[MAX_PATH * 6 - 1] = 0;
    return _wpopen(command, L"w");
}

/* --------------------------------------------------------------- recording */

static void replace_extension(WCHAR *path, const WCHAR *extension)
{
    WCHAR *dot = wcsrchr(path, L'.');
    WCHAR *slash = wcsrchr(path, ES_DIRSEP);
    if (dot && (!slash || dot > slash)) *dot = 0;
    wcsncat(path, extension, MAX_PATH * 2 - wcslen(path) - 1);
}

EsRecorder *es_recorder_open(const WCHAR *path, int format, int width, int height,
                             double fps, int quality)
{
    EsRecorder *rec;
    const WCHAR *target = path;
    WCHAR ffmpeg[MAX_PATH * 2];

    if (!path || width <= 0 || height <= 0) return NULL;
    if (fps < 1.0) fps = 1.0;
    if (fps > 60.0) fps = 60.0;

    rec = (EsRecorder *)es_xmalloc(sizeof(EsRecorder));
    memset(rec, 0, sizeof(*rec));
    rec->format = format;
    rec->width = width & ~1; /* x264 / yuv420 need even dimensions */
    rec->height = height & ~1;
    if (rec->width <= 0) rec->width = 2;
    if (rec->height <= 0) rec->height = 2;
    rec->fps = fps;
    rec->quality = quality > 0 ? quality : 85;
    rec->start_ms = es_now_ms();

    if (format == ES_REC_MP4) {
        if (find_ffmpeg(ffmpeg, MAX_PATH * 2)) {
            rec->pipe = open_ffmpeg_pipe(ffmpeg, path, rec->width, rec->height,
                                         fps, rec->quality);
            if (rec->pipe) return rec;
            snprintf(rec->note, sizeof(rec->note),
                     "failed to start ffmpeg; fell back to MJPEG AVI");
        } else {
            snprintf(rec->note, sizeof(rec->note),
                     "ffmpeg not found; recorded as MJPEG AVI instead");
        }
        wcsncpy(rec->path, path, MAX_PATH * 2 - 1);
        rec->path[MAX_PATH * 2 - 1] = 0;
        replace_extension(rec->path, L".avi");
        target = rec->path;
        format = ES_REC_AVI;
        rec->format = ES_REC_AVI;
    }

    if (format == ES_REC_PNG) {
        wcsncpy(rec->dir, path, MAX_PATH * 2 - 1);
        rec->dir[MAX_PATH * 2 - 1] = 0;
        if (!CreateDirectoryW(rec->dir, NULL) &&
            GetLastError() != ERROR_ALREADY_EXISTS) {
            snprintf(rec->note, sizeof(rec->note), "cannot create output directory");
            free(rec);
            return NULL;
        }
        rec->format = ES_REC_PNG;
        return rec;
    }

    if (format == ES_REC_AVI) {
        wcsncpy(rec->path, target, MAX_PATH * 2 - 1);
        rec->path[MAX_PATH * 2 - 1] = 0;
        rec->file = _wfopen(rec->path, L"wb");
        if (!rec->file) {
            snprintf(rec->note, sizeof(rec->note), "cannot open output file");
            free(rec);
            return NULL;
        }
        avi_write_header(rec);
        rec->format = ES_REC_AVI;
        return rec;
    }

    rec->format = format;
    return rec;
}

const char *es_recorder_note(EsRecorder *rec)
{
    if (!rec) return "";
    return rec->note;
}

/* 实际落盘的路径/格式：mp4 回落成 avi 时，这里给出的才是真实文件。 */
const WCHAR *es_recorder_path(EsRecorder *rec)
{
    return rec ? rec->path : L"";
}

int es_recorder_format(EsRecorder *rec)
{
    return rec ? rec->format : ES_REC_AVI;
}

static int png_sequence_add(EsRecorder *rec, const EsImage *img)
{
    WCHAR path[MAX_PATH * 3];
    int written;
    _snwprintf(path, MAX_PATH * 3, L"%s" ES_DIRSEP_STR L"frame-%06d.png", rec->dir,
               rec->frames + 1);
    path[MAX_PATH * 3 - 1] = 0;
    written = es_write_image(img, path, NULL);
    if (!written) return 0;
    rec->frames++;
    return 1;
}

BOOL es_recorder_add(EsRecorder *rec, const EsImage *img, unsigned long long t_ms)
{
    (void)t_ms;
    if (!rec || !img || !img->px) return FALSE;

    if (rec->format == ES_REC_PNG) {
        return png_sequence_add(rec, img) != 0;
    }

    if (rec->format == ES_REC_MP4 && rec->pipe) {
        size_t row_bytes = (size_t)rec->width * 4;
        size_t written = 0;
        int y;
        int rows = img->h < rec->height ? img->h : rec->height;
        int cols = img->w < rec->width ? img->w : rec->width;
        for (y = 0; y < rec->height; ++y) {
            if (y < rows) {
                size_t n = fwrite(img->px + (size_t)y * img->w * 4, 1,
                                  (size_t)cols * 4, rec->pipe);
                written += n;
                if (n != (size_t)cols * 4) return FALSE;
                if (cols < rec->width) {
                    size_t pad = row_bytes - (size_t)cols * 4;
                    if (fwrite(img->px, 1, pad, rec->pipe) != pad) return FALSE;
                    written += pad;
                }
            } else {
                if (fwrite(img->px, 1, row_bytes, rec->pipe) != row_bytes)
                    return FALSE;
                written += row_bytes;
            }
        }
        rec->bytes += written;
        rec->frames++;
        return TRUE;
    }

    {
        EsBuffer jpeg = {0};
        int ok;
        if (!es_encode_jpeg(img, rec->quality, &jpeg)) return FALSE;
        ok = avi_add_jpeg(rec, jpeg.data, jpeg.len);
        if (ok) {
            es_buffer_reset(&rec->last_jpeg);
            rec->last_jpeg.data = jpeg.data;
            rec->last_jpeg.len = jpeg.len;
            rec->last_jpeg.cap = jpeg.cap;
        } else {
            es_buffer_free(&jpeg);
        }
        return ok != 0;
    }
}

BOOL es_recorder_add_duplicate(EsRecorder *rec)
{
    if (!rec) return FALSE;
    if (rec->format == ES_REC_AVI && rec->last_jpeg.data) {
        if (!avi_add_jpeg(rec, rec->last_jpeg.data, rec->last_jpeg.len)) return FALSE;
        rec->duplicated++;
        return TRUE;
    }
    rec->dropped++;
    return TRUE;
}

BOOL es_recorder_close(EsRecorder *rec, EsRecordStats *stats)
{
    int ok = 1;
    if (!rec) return FALSE;
    if (rec->format == ES_REC_AVI && rec->file) {
        ok = avi_close(rec);
    } else if (rec->format == ES_REC_MP4 && rec->pipe) {
        if (_pclose(rec->pipe) == -1) ok = 0;
        rec->pipe = NULL;
    }
    if (stats) {
        memset(stats, 0, sizeof(*stats));
        stats->frames = rec->frames;
        stats->dropped = rec->dropped;
        stats->duplicate = rec->duplicated;
        stats->bytes = rec->bytes;
        stats->seconds = rec->fps > 0 ? (double)rec->frames / rec->fps : 0.0;
        stats->error = ok ? 0 : ES_ERR_WRITE;
    }
    free(rec->index_offsets);
    free(rec->index_sizes);
    es_buffer_free(&rec->last_jpeg);
    free(rec);
    return ok != 0;
}

/* ---------------------------------------------------------------- stream */

BOOL es_stream_write(FILE *stream, const EsImage *img, int quality, int index,
                     unsigned long long t_ms)
{
    EsBuffer jpeg = {0};
    size_t length;
    if (!stream || !img) return FALSE;
    if (!es_encode_jpeg(img, quality, &jpeg)) return FALSE;
    length = jpeg.len;
    fprintf(stream,
            "{\"type\":\"frame\",\"index\":%d,\"t_ms\":%llu,\"w\":%d,\"h\":%d,"
            "\"bytes\":%llu,\"format\":\"jpeg\"}\n",
            index, t_ms, img->w, img->h, (unsigned long long)length);
    if (fwrite(jpeg.data, 1, length, stream) != length) {
        es_buffer_free(&jpeg);
        return FALSE;
    }
    fputc('\n', stream);
    if (fflush(stream) != 0) {
        es_buffer_free(&jpeg);
        return FALSE;
    }
    es_buffer_free(&jpeg);
    return TRUE;
}
