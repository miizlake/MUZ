FROM node:22-alpine

WORKDIR /app
COPY package.json ./
RUN npm install --omit=dev --ignore-scripts

COPY registry-server ./registry-server

ENV NODE_ENV=production
ENV HOST=0.0.0.0
ENV PORT=4873
ENV MUZ_REGISTRY_DATA_DIR=/data

VOLUME ["/data"]
EXPOSE 4873

USER node
CMD ["node", "--experimental-strip-types", "registry-server/server.ts"]
