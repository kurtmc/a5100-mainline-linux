#!/usr/bin/env python3
"""Writes the simple parts of tools/gpu/record_gl.c and play_gl.c, from the declarations of OpenGL ES: gl_calls.py INCLUDE OUT. INCLUDE is a folder with GLES2/gl2.h and gl2ext.h, OUT gets gl_ids.h, gl_record.h and gl_play.h."""
import re, sys

EXTENSIONS = """glMapBufferRangeEXT glMapBufferOES glUnmapBufferOES glFlushMappedBufferRangeEXT glDiscardFramebufferEXT glGenVertexArraysOES glBindVertexArrayOES glDeleteVertexArraysOES
glEGLImageTargetTexture2DOES glTexStorage2DEXT glBlitFramebufferNV glInsertEventMarkerEXT glPushGroupMarkerEXT glPopGroupMarkerEXT glObjectLabelKHR""".split()
OWN = "glShaderSource glVertexAttribPointer glDrawArrays glDrawElements glMapBufferRangeEXT glMapBufferOES glUnmapBufferOES glEGLImageTargetTexture2DOES glGetIntegerv glGetString glBindFramebuffer".split()  # written by hand
BYTES = {"glBufferData": "size", "glBufferSubData": "size", "glTexImage2D": "picture(width, height, format, type)", "glTexSubImage2D": "picture(width, height, format, type)", "glCompressedTexImage2D": "imageSize",
         "glCompressedTexSubImage2D": "imageSize", "glBindAttribLocation": "text(name)", "glGetUniformLocation": "text(name)", "glGetAttribLocation": "text(name)", "glDiscardFramebufferEXT": "4 * numAttachments",
         "glInsertEventMarkerEXT": "text(marker)", "glPushGroupMarkerEXT": "text(marker)", "glObjectLabelKHR": "text(label)", "glTexParameterfv": "4", "glTexParameteriv": "4"}


def data_of(name):
    m = re.fullmatch(r"glUniform([1-4])[fi]v", name)
    if m: return f"4 * {m[1]} * count"
    m = re.fullmatch(r"glUniformMatrix([2-4])fv", name)
    if m: return f"4 * {m[1]} * {m[1]} * count"
    m = re.fullmatch(r"glVertexAttrib([1-4])fv", name)
    if m: return f"4 * {m[1]}"
    return "4 * n" if re.match(r"gl(Delete|Gen)\w+s(OES)?$", name) else BYTES.get(name)


def main():
    found = {}
    for file in ("gl2.h", "gl2ext.h"):
        for m in re.finditer(r"GL_APICALL (.+?) ?GL_APIENTRY (\w+) \(([^;]*)\);", open(f"{sys.argv[1]}/GLES2/{file}").read()):
            if file == "gl2.h" or m[2] in EXTENSIONS: found[m[2]] = (m[1], m[3])
    names = sorted(found)
    out = ["enum {"] + [f"\tID_{n}," for n in names] + ["\tID_GL };", "static const char *const gl_names[] = {"] + [f'\t"{n}",' for n in names] + ["};"]
    record, play = [], []
    for n in names:
        result, params = found[n]
        # (type, name)
        p = [] if params == "void" else [re.fullmatch(r"(.*?)(\w+)", x.strip()).groups() for x in params.split(",")]
        call = ", ".join(a for _, a in p)
        out.append(f"typedef {result} (*T_{n})({params});")
        if n in OWN: continue
        size, making, pointer = data_of(n), re.match(r"glGen[A-Z]\w+s(OES)?$", n), max((i for i, (t, _) in enumerate(p) if "*" in t), default=None)
        record.append(f"static {result} my_{n}({params})\n{{")
        words = "".join(f" {'real' if t.strip() == 'GLfloat' else 'word'}({'(uintptr_t)' if '*' in t else ''}{a});" for t, a in p)
        if making: record.append(f"\tNEXT({n})({call});")
        elif result != "void": record.append(f"\t{result} result = NEXT({n})({call});")
        record.append(f"\tbegin(ID_{n});{words}")
        if size: record.append(f"\tsome({p[pointer][1]}, {size});")
        if result != "void" and "*" not in result: record.append("\tword(result);")
        record.append("\tend();")
        if not making: record.append("\treturn result;" if result != "void" else f"\tNEXT({n})({call});")
        record.append("}")
        values = []
        for i, (t, a) in enumerate(p):
            if "*" in t: values.append("made" if making else "bytes(d)" if size and i == pointer else "(void *)scratch")
            else: values.append(f"real(w[{i}])" if t.strip() == "GLfloat" else f"w[{i}]")
        play.append(f"\tcase ID_{n}: {{ const uint32_t *d = w + {len(p)}; (void)d; " + (f"GLuint made[64]; gl.{n[2:]}({', '.join(values)}); same(made, d, w[0]); " if making else
                    f"uint32_t r = gl.{n[2:]}({', '.join(values)}); check({'made_name' if 'Create' in n or 'Location' in n else 'other'}, r, d{' + 1 + (d[0] + 3) / 4' if size else ''}); " if result != "void" and "*" not in result else f"gl.{n[2:]}({', '.join(values)}); ") + "break; }")
    record += ["static void *const mine[] = {"] + [f"\t[ID_{n}] = my_{n}," for n in names] + ["};"]
    play = ["static struct {"] + [f"\tT_{n} {n[2:]};" for n in names] + ["} gl;", "#define SIMPLE_CALLS \\"] + [x + " \\" for x in play] + [""]
    for name, lines in (("ids", out), ("record", record), ("play", play)): open(f"{sys.argv[2]}/gl_{name}.h", "w").write("\n".join(["/* Made by tools/gpu/gl_calls.py */"] + lines) + "\n")


main()
