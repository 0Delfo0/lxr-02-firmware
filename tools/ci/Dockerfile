# The tools of tools/check.sh, so that the pipeline does not install them at every run (#161).
#
#   docker build -t <server>/<owner>/lxr-check:<date> tools/ci && docker push <server>/<owner>/lxr-check:<date>
#
# and then IMAGE in .forgejo/workflows/check.yml names it. Build it again when packages.txt
# changes: until then the pipeline installs what is missing. The Ubuntu here and the one in
# check.yml have to be the same, digest included: the pipeline unpacks these layers over it.
#
# /opt/arm-14.3 is the compiler the maintainer of erica-synths/lxr-desktop-app builds with.
# Of the C library only the variant this firmware links is kept, thumb/v7e-m+dp.

FROM ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd AS arm
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends xz-utils > /dev/null
ADD --checksum=sha256:8f6903f8ceb084d9227b9ef991490413014d991874a1e34074443c2a72b14dbd \
    https://developer.arm.com/-/media/Files/downloads/gnu/14.3.rel1/binrel/arm-gnu-toolchain-14.3.rel1-x86_64-arm-none-eabi.tar.xz \
    /arm.tar.xz
COPY prune.sh /
RUN mkdir /opt/arm-14.3 && tar -xf /arm.tar.xz -C /opt/arm-14.3 --strip-components=1 \
 && rm -rf /opt/arm-14.3/share /opt/arm-14.3/bin/*gdb* && sh /prune.sh /opt/arm-14.3

FROM ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd
COPY packages.txt prune.sh /tmp/
RUN apt-get update -qq \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends $(cat /tmp/packages.txt) > /dev/null \
 && sh /tmp/prune.sh /usr/lib/arm-none-eabi /usr/lib/gcc/arm-none-eabi \
 && rm -rf /var/lib/apt/lists/* /var/cache/apt/* /usr/share/doc /usr/share/man /tmp/*
COPY --from=arm /opt/arm-14.3 /opt/arm-14.3
