FROM alpine:latest
RUN apk add --no-cache python3 git openssl sudo qemu-aarch64 e2fsprogs dtc android-tools xz multipath-tools util-linux losetup \
 && adduser -D -u 1000 builder \
 && echo 'builder ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/builder \
 && git clone --depth 1 --branch 3.13.0 https://gitlab.nura.eco/postmarketOS/pmbootstrap.git /opt/pmbootstrap \
 && ln -s /opt/pmbootstrap/pmbootstrap.py /usr/local/bin/pmbootstrap
COPY entry.sh /usr/local/bin/entry.sh
ENTRYPOINT ["/usr/local/bin/entry.sh"]
