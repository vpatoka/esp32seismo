# SPDX-License-Identifier: MIT
# Offline period extension. Build: docker build -t vseismo/period-extend tools/period_extend
FROM python:3.12-slim-bookworm
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
COPY period_extend.py test_period_extend.py ./
# Tests as root at build time; the runtime MPLCONFIGDIR below must stay
# creatable by any user, so it isn't used here.
RUN PYTHONDONTWRITEBYTECODE=1 python -m unittest -q test_period_extend
WORKDIR /work
ENV MPLCONFIGDIR=/tmp/matplotlib
ENTRYPOINT ["python", "/app/period_extend.py"]
