FROM eclipse-temurin:21-jdk
COPY app/ /app/
RUN cd /app && javac -d /app/classes Job.java && mkdir -p /app/out && chmod 0777 /app/out
