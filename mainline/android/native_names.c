/* Zygote's first fork without a long search. Just before it Android looks for each native method that nobody has registered, by name, in every library that zygote has loaded and in all that those need. In this image that is 65 methods with about 12 million instructions each.
 * 45 of them are in libopenjdk.so, so they are registered here. Zygote loads libcompiler_rt.so as its last library before that search: this file is built under that name, and needs the true one, which tools/android_dex.py names libcompiler_rx.so.
 * Where something is not as expected, nothing is registered, and Android searches as before. */
#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>
#include <stdio.h>

#define ATTRIBUTES "Lsun/nio/fs/UnixFileAttributes;"
static const struct { const char* name; const char* type; } files[] = {
	{"access0", "(JI)V"}, {"chmod0", "(JI)V"}, {"chown0", "(JII)V"}, {"close", "(I)V"}, {"closedir", "(J)V"}, {"dup", "(I)I"}, {"fchmod", "(II)V"}, {"fchown", "(III)V"}, {"fclose", "(J)V"},
	{"fdopendir", "(I)J"}, {"fopen0", "(JJ)J"}, {"fpathconf", "(II)J"}, {"fstat", "(I" ATTRIBUTES ")V"}, {"fstatat0", "(IJI" ATTRIBUTES ")V"}, {"futimes", "(IJJ)V"}, {"getgrgid", "(I)[B"},
	{"getgrnam0", "(J)I"}, {"getpwnam0", "(J)I"}, {"getpwuid", "(I)[B"}, {"lchown0", "(JII)V"}, {"link0", "(JJ)V"}, {"lstat0", "(J" ATTRIBUTES ")V"}, {"mkdir0", "(JI)V"}, {"mknod0", "(JIJ)V"},
	{"open0", "(JII)I"}, {"openat0", "(IJII)I"}, {"opendir0", "(J)J"}, {"pathconf0", "(JI)J"}, {"read", "(IJI)I"}, {"readdir", "(J)[B"}, {"readlink0", "(J)[B"}, {"realpath0", "(J)[B"},
	{"rename0", "(JJ)V"}, {"renameat0", "(IJIJ)V"}, {"rmdir0", "(J)V"}, {"stat0", "(J" ATTRIBUTES ")V"}, {"statvfs0", "(JLsun/nio/fs/UnixFileStoreAttributes;)V"}, {"strerror", "(I)[B"},
	{"symlink0", "(JJ)V"}, {"unlink0", "(J)V"}, {"unlinkat0", "(IJI)V"}, {"utimes0", "(JJJ)V"}, {"write", "(IJI)I"}},
	polls[] = {{"interrupt", "(I)V"}, {"poll0", "(JIJ)I"}};

// 19 of the other 20 are in no library of this image. Here they get a function that throws the error of Android's search, word for word. (The last one, Font.Builder.nGetReleaseNativeFont, is a @CriticalNative: it gets no environment and could not throw.)
#define NOWHERE(X) \
	X(runFinalization0, "java/lang/Runtime", "()V", "void java.lang.Runtime.runFinalization0()", "Java_java_lang_Runtime_runFinalization0", "__") \
	X(allocateInstance, "jdk/internal/misc/Unsafe", "(Ljava/lang/Class;)Ljava/lang/Object;", "java.lang.Object jdk.internal.misc.Unsafe.allocateInstance(java.lang.Class)", "Java_jdk_internal_misc_Unsafe_allocateInstance", "__Ljava_lang_Class_2") \
	X(getJdkSpecialVersion, "sun/misc/Version", "()Ljava/lang/String;", "java.lang.String sun.misc.Version.getJdkSpecialVersion()", "Java_sun_misc_Version_getJdkSpecialVersion", "__") \
	X(getJdkVersionInfo, "sun/misc/Version", "()V", "void sun.misc.Version.getJdkVersionInfo()", "Java_sun_misc_Version_getJdkVersionInfo", "__") \
	X(getJvmSpecialVersion, "sun/misc/Version", "()Ljava/lang/String;", "java.lang.String sun.misc.Version.getJvmSpecialVersion()", "Java_sun_misc_Version_getJvmSpecialVersion", "__") \
	X(getJvmVersionInfo, "sun/misc/Version", "()Z", "boolean sun.misc.Version.getJvmVersionInfo()", "Java_sun_misc_Version_getJvmVersionInfo", "__") \
	X(remoteInetAddress, "sun/nio/ch/Net", "(Ljava/io/FileDescriptor;)Ljava/net/InetAddress;", "java.net.InetAddress sun.nio.ch.Net.remoteInetAddress(java.io.FileDescriptor)", "Java_sun_nio_ch_Net_remoteInetAddress", "__Ljava_io_FileDescriptor_2") \
	X(remotePort, "sun/nio/ch/Net", "(Ljava/io/FileDescriptor;)I", "int sun.nio.ch.Net.remotePort(java.io.FileDescriptor)", "Java_sun_nio_ch_Net_remotePort", "__Ljava_io_FileDescriptor_2") \
	X(getSystemPackage0, "java/lang/Package", "(Ljava/lang/String;)Ljava/lang/String;", "java.lang.String java.lang.Package.getSystemPackage0(java.lang.String)", "Java_java_lang_Package_getSystemPackage0", "__Ljava_lang_String_2") \
	X(getSystemPackages0, "java/lang/Package", "()[Ljava/lang/String;", "java.lang.String[] java.lang.Package.getSystemPackages0()", "Java_java_lang_Package_getSystemPackages0", "__") \
	X(getSystemGMTOffsetID, "java/util/TimeZone", "()Ljava/lang/String;", "java.lang.String java.util.TimeZone.getSystemGMTOffsetID()", "Java_java_util_TimeZone_getSystemGMTOffsetID", "__") \
	X(getSystemTimeZoneID, "java/util/TimeZone", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", "java.lang.String java.util.TimeZone.getSystemTimeZoneID(java.lang.String, java.lang.String)", "Java_java_util_TimeZone_getSystemTimeZoneID", "__Ljava_lang_String_2Ljava_lang_String_2") \
	X(getInstancesOfClasses, "dalvik/system/VMDebug", "([Ljava/lang/Class;Z)[[Ljava/lang/Object;", "java.lang.Object[][] dalvik.system.VMDebug.getInstancesOfClasses(java.lang.Class[], boolean)", "Java_dalvik_system_VMDebug_getInstancesOfClasses", "___3Ljava_lang_Class_2Z") \
	X(nativeListModules, "android/hardware/radio/RadioManager", "(Ljava/util/List;)I", "int android.hardware.radio.RadioManager.nativeListModules(java.util.List)", "Java_android_hardware_radio_RadioManager_nativeListModules", "__Ljava_util_List_2") \
	X(enableFreezer, "android/os/Process", "(Z)V", "void android.os.Process.enableFreezer(boolean)", "Java_android_os_Process_enableFreezer", "__Z") \
	X(rsnAllocationData2D, "android/renderscript/RenderScript", "(JJIIIILandroid/graphics/Bitmap;)V", "void android.renderscript.RenderScript.rsnAllocationData2D(long, long, int, int, int, int, android.graphics.Bitmap)", "Java_android_renderscript_RenderScript_rsnAllocationData2D", "__JJIIIILandroid_graphics_Bitmap_2") \
	X(rsnContextBindSampler, "android/renderscript/RenderScript", "(JII)V", "void android.renderscript.RenderScript.rsnContextBindSampler(long, int, int)", "Java_android_renderscript_RenderScript_rsnContextBindSampler", "__JII") \
	X(rsnContextSetSurfaceTexture, "android/renderscript/RenderScript", "(JIILandroid/graphics/SurfaceTexture;)V", "void android.renderscript.RenderScript.rsnContextSetSurfaceTexture(long, int, int, android.graphics.SurfaceTexture)", "Java_android_renderscript_RenderScript_rsnContextSetSurfaceTexture", "__JIILandroid_graphics_SurfaceTexture_2") \
	X(canReadBpfTimes, "com/android/internal/os/KernelSingleUidTimeReader", "()Z", "boolean com.android.internal.os.KernelSingleUidTimeReader.canReadBpfTimes()", "Java_com_android_internal_os_KernelSingleUidTimeReader_canReadBpfTimes", "__")
#define THROW(name, class, type, method, start, end) static void name(JNIEnv* env) { \
	(*env)->ThrowNew(env, (*env)->FindClass(env, "java/lang/UnsatisfiedLinkError"), "No implementation found for " method " (tried " start " and " start end ")"); }
NOWHERE(THROW)
#define ENTRY(name, class, type, method, start, end) {class, {#name, type, name}},
static const struct { const char* class; JNINativeMethod method; } nowhere[] = {NOWHERE(ENTRY)};

#define COUNT(x) (int)(sizeof(x) / sizeof(*x))

static int add(JNIEnv* env, void* library, const char* class, const char* start, const void* list, int count) {
	const typeof(*files)* from = list;
	JNINativeMethod to[COUNT(files)];
	for (int k = 0; k < count; k++) {
		char name[99];
		snprintf(name, sizeof name, "%s%s", start, from[k].name);
		to[k] = (JNINativeMethod){from[k].name, from[k].type, dlsym(library, name)};
		if (!to[k].fnPtr) return 0;
	}
	jclass c = (*env)->FindClass(env, class);
	return c && (*env)->RegisterNatives(env, c, to, count) == JNI_OK;
}

JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void* unused) {
	JNIEnv* env;
	if ((*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
	void* linker = dlopen("libdl_android.so", RTLD_NOW | RTLD_NOLOAD);
	struct android_namespace_t* (*get)(const char*) = linker ? dlsym(linker, "android_get_exported_namespace") : 0;
	android_dlextinfo where = {.flags = ANDROID_DLEXT_USE_NAMESPACE, .library_namespace = get ? get("com_android_art") : 0};  // Android keeps the libraries of its Java machine apart
	void* library = where.library_namespace ? android_dlopen_ext("libopenjdk.so", RTLD_NOW | RTLD_NOLOAD, &where) : 0;
	if (!library || !add(env, library, "sun/nio/fs/UnixNativeDispatcher", "Java_sun_nio_fs_UnixNativeDispatcher_", files, COUNT(files))
	    || !add(env, library, "sun/nio/ch/PollArrayWrapper", "Java_sun_nio_ch_PollArrayWrapper_", polls, COUNT(polls))) {
		(*env)->ExceptionClear(env);
		__android_log_print(ANDROID_LOG_WARN, "a5100", "native methods not registered, zygote searches for them: %s", library ? "libopenjdk.so has changed" : "no libopenjdk.so");
	}
	for (int k = 0; k < COUNT(nowhere); k++) {
		jclass c = (*env)->FindClass(env, nowhere[k].class);
		if (!c || (*env)->RegisterNatives(env, c, &nowhere[k].method, 1) != JNI_OK) (*env)->ExceptionClear(env);
	}
	return JNI_VERSION_1_6;
}
