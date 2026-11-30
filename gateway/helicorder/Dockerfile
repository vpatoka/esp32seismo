# SPDX-License-Identifier: MIT
# Helicorder images from the SDS archive. Built by gateway/compose.yaml.
FROM python:3.12-slim-bookworm
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY helicorder.py test_helicorder.py ./
# Tests as root at build time; the runtime MPLCONFIGDIR below must stay
# creatable by any user, so it isn't used here.
RUN PYTHONDONTWRITEBYTECODE=1 python -m unittest -q test_helicorder
ENV MPLCONFIGDIR=/tmp/matplotlib PYTHONUNBUFFERED=1
ENTRYPOINT ["python", "/app/helicorder.py"]
