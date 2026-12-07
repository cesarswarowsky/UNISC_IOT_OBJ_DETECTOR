FROM python:3.7.17-slim-bullseye

ENV PYTHONUNBUFFERED=1 MPLBACKEND=Agg CUDA_VISIBLE_DEVICES=-1 \
    TF_NUM_INTRAOP_THREADS=4 TF_NUM_INTEROP_THREADS=2 OMP_NUM_THREADS=2 \
    DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1

RUN printf 'deb https://deb.debian.org/debian bullseye main\n' > /etc/apt/sources.list \
    && apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl xz-utils libgl1 libglib2.0-0 libgomp1 libssl1.1 \
    && rm -rf /var/lib/apt/lists/*

COPY requirements.txt /tmp/requirements.txt
RUN pip install --no-cache-dir -r /tmp/requirements.txt

WORKDIR /opt/maix_train
RUN curl --fail --location --retry 3 \
      https://codeload.github.com/sipeed/maix_train/tar.gz/99605f057d466a8be5d8491508a614bf27784ae2 \
      -o /tmp/maix_train.tar.gz \
    && tar -xzf /tmp/maix_train.tar.gz --strip-components=1 \
    && rm /tmp/maix_train.tar.gz \
    && mkdir -p tools/ncc/ncc_v0.1 \
    && curl --fail --location --retry 3 \
      https://github.com/kendryte/nncase/releases/download/v0.1.0-rc5/ncc-linux-x86_64.tar.xz \
      -o /tmp/ncc.tar.xz \
    && tar -xJf /tmp/ncc.tar.xz -C tools/ncc/ncc_v0.1 \
    && rm /tmp/ncc.tar.xz \
    && test -x tools/ncc/ncc_v0.1/ncc \
    && test -s train/detector/weights/mobilenet_7_5_224_tf_no_top.h5 \
    && python train.py init \
    && printf '\ndetector_train_epochs = int(os.environ.get("UNISC_EPOCHS", "40"))\ndetector_train_one_class_min_img_num = int(os.environ.get("UNISC_TRAIN_MIN", "100"))\n' >> instance/config.py

# Validation can produce a batch smaller than the configured batch size.
RUN sed -i 's/create_conf_mask(y_true, pred_tensor, batch_size)/create_conf_mask(y_true, pred_tensor, tf.shape(y_true)[0])/' \
    train/detector/yolo/backend/loss.py \
    && grep -F 'create_conf_mask(y_true, pred_tensor, tf.shape(y_true)[0])' train/detector/yolo/backend/loss.py

# Calibrate with the available images when the dataset has fewer than 20.
RUN sed -i 's/, sample_num, replace=False)/, min(sample_num, self.datasets_x.shape[0]), replace=False)/' \
    train/detector/__init__.py \
    && grep -F 'min(sample_num, self.datasets_x.shape[0])' train/detector/__init__.py

ENTRYPOINT ["python", "train.py", "-t", "detector", "-z", "/work/dataset.zip", "-o", "/work/output", "train"]
