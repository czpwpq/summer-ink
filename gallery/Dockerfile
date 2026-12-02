FROM node:22-bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends python3 python3-venv fonts-noto-cjk fonts-dejavu-core ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY requirements.txt /app/
RUN python3 -m venv /opt/venv && /opt/venv/bin/pip install --no-cache-dir -r requirements.txt
COPY server.py calendar_face.py device_auth.py secure_transport.py render.js algorithm.html index.html login.html /app/
ENV PYTHONUNBUFFERED=1
EXPOSE 8844
CMD ["/opt/venv/bin/python","server.py","--host","0.0.0.0","--port","8844","--config","/data/config.json"]
