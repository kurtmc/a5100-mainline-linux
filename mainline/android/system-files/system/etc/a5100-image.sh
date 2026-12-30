# Keeps what this start has worked out for the next ones: where programs find their libraries and Java its classes (init.rc). It runs when Android is up, so nothing is kept from a start that failed.
# On the disk there is all of it or nothing, also after a power cut: every file is written before the folder gets its name. boot.sh checks "id" and "sum".
cd /data/a5100 && rm -rf image image.new && cp -r /linkerconfig image.new && cd image.new || exit
cp /data/system/environ/classpath . && cp /data/image-id id && chmod -R a+rX . && find . -type f ! -name sum | sort | xargs md5sum > sum && fsync $(find .) && cd .. && mv image.new image && fsync .
