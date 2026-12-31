FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
# Taimezone設定
ENV TZ=Asia/Tokyo
RUN ln -snf /usr/share/zoneinfo/$TZ /etc/localtime && echo $TZ > /etc/timezone

# locales設定
RUN apt-get update && apt-get install -y locales && \
    sed -i -e 's/# ja_JP.UTF-8 UTF-8/ja_JP.UTF-8 UTF-8/' /etc/locale.gen && \
    locale-gen ja_JP.UTF-8 && \
    update-locale LANG=ja_JP.UTF-8 && \
    rm -rf /var/lib/apt/lists/*
ENV LANG=ja_JP.UTF-8
ENV LANGUAGE=ja_JP:ja
ENV LC_ALL=ja_JP.UTF-8

ARG USER_ID=1000
ARG GROUP_ID=1000
ARG USER_NAME=player

# 必要なパッケージのインストール
RUN apt-get update && \
    apt-get install -y \
    build-essential \
    pkg-config \
    cmake \
    gdb \
    vim \
    ca-certificates \
    curl \
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

RUN set -eux; \
  if getent group ${GROUP_ID} >/dev/null; then \
    EXISTING_GROUP=$(getent group ${GROUP_ID} | cut -d: -f1); \
    groupmod -n ${USER_NAME} "${EXISTING_GROUP}"; \
  else \
    groupadd --gid ${GROUP_ID} ${USER_NAME}; \
  fi; \
  if getent passwd ${USER_ID} >/dev/null; then \
    EXISTING_USER=$(getent passwd ${USER_ID} | cut -d: -f1); \
    usermod -l ${USER_NAME} -d /home/${USER_NAME} -m "${EXISTING_USER}"; \
  else \
    useradd --uid ${USER_ID} --gid ${GROUP_ID} -m -s /bin/bash ${USER_NAME}; \
  fi; \
  usermod -aG sudo ${USER_NAME}; \
  echo '%sudo ALL=(ALL) NOPASSWD:ALL' >/etc/sudoers.d/010-sudo-nopasswd; \
  chmod 0440 /etc/sudoers.d/010-sudo-nopasswd; \
  mkdir -p /workspace && chown -R ${USER_ID}:${GROUP_ID} /workspace /opt /usr/local

ENV HOME=/home/${USER_NAME}

WORKDIR /workspace
USER ${USER_NAME}
CMD ["/bin/bash"]