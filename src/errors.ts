export interface Failure {
  code: string;
  message: string;
  retryable: boolean;
  retry_after_seconds?: number;
  stderr_tail?: string;
}

export class TaskError extends Error {
  readonly detail: Failure;
  constructor(code: string, message: string, retryable = false, delay?: number) {
    super(message);
    this.detail = { code, message, retryable };
    if (delay !== undefined) this.detail.retry_after_seconds = Math.max(1, Math.ceil(delay));
  }
}

export function failure(error: unknown): Failure {
  if (error instanceof TaskError) return error.detail;
  return {
    code: "INTERNAL_ERROR",
    message: error instanceof Error ? error.message.slice(0, 400) : "Internal error",
    retryable: false,
  };
}
