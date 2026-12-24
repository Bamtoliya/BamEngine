import { z } from "zod";
import { ToolResponsePayload } from "../router.js";

export const vec2 = z.array(z.number()).length(2);
export const vec3 = z.array(z.number()).length(3);
export const vec4 = z.array(z.number()).length(4);

export function toMcpToolResult(payload: ToolResponsePayload) {
  const content: Array<
    | { type: "text"; text: string }
    | { type: "image"; data: string; mimeType: string }
  > = [
    {
      type: "text",
      text: JSON.stringify(payload.data, null, 2),
    },
  ];

  if (payload.imageBase64) {
    content.push({
      type: "image",
      data: payload.imageBase64,
      mimeType: payload.imageMimeType ?? "image/png",
    });
  }

  return {
    content,
    isError: payload.isError ?? false,
  };
}
