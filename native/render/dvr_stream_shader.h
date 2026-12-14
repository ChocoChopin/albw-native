/* Pure authored shader source export for a private consumer GL context.
 * Output strings are malloc-owned by the caller. No shared GL program or
 * renderer state is accessed. H3D defines/body are explicit inputs. */
#ifndef DVR_STREAM_SHADER_H
#define DVR_STREAM_SHADER_H
int render_stream_shader_sources(int program, const char *h3d_body,
    const char *h3d_defines, int debug_mode, char **vertex, char **fragment);
#endif
